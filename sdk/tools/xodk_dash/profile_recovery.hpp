// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RECOVER on the XBOX LIVE tab: bringing a profile of the active service onto this console
// (<xodk/live/profiles.hpp>, StartRecoverProfile) in two requests, each from one page of fields with a button.
// Without a recovery key, the service is asked to e-mail one to the profile's address (the gamertag alone is sent);
// with the key, the profile is recovered (the gamertag and the key). Here are the flow's steps and what each answer
// or reply of the service leads to, and the pages' rules, on plain values, so they are tested on the PC
// (tests/xodk_dash_host). The texts of the outcomes and the service's codes are profile_creation's, which ADD shares;
// main.cpp runs the steps and talks to the service.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include "profile_creation.hpp"

namespace dash::profile_recovery {

// --- The steps

enum class Step : uint8_t {
    ASK_KEY,       // DO YOU HAVE A RECOVERY KEY? is asked
    SEND_PAGE,     // no key: the gamertag, and the SEND KEY button
    SENDING_KEY,   // the service is asked to send a key; B cancels
    RECOVER_PAGE,  // a key: the gamertag and the key, and the RECOVER button
    REGISTERING,   // the console is registered with the gamertag and the key; B cancels
    RECOVERING,    // the service is asked for the profile; B cancels
    DONE,          // the flow is over
};

// What the service's answer to a request means for the flow.
enum class Reply : uint8_t {
    NONE,         // the step asked the service nothing
    KEY_SENT,     // the service took the request for a key
    REGISTERED,   // the service holds the console's keys
    RECOVERED,    // the profile is on the console
    WRONG_KEY,
    KEY_EXPIRED,  // the accounts service's: expired, used or void; a new one can be sent
    OTHER,        // any other end: a refusal, no network, a full console
};

// The reply an outcome is: a refused key is a wrong one, and so is the accounts service's code for one
// (profile_creation's codes), whose code for an expired key is the other.
[[nodiscard]] Reply ClassifyReply(profile_creation::Outcome outcome, uint32_t serviceCode);

// The step after step, by its answer (profile_creation::Answer: yes or a page's button, no, B) or, for the three
// steps that ask the service, its reply:
// - the first question's yes goes to the page with the key, its no to the page that sends one, and B leaves;
// - the send page's button asks for a key and the other page's registers the console (at once: the key lives 15
//   minutes); a page's B goes back to the first question;
// - a key that was sent goes on to the page with the key, the gamertag kept; any other reply goes back to the page
//   that sends one;
// - a registered console goes on to the recovery; any other reply, a wrong key among them, goes back to the page
//   with the key;
// - a recovered profile ends the flow; an expired key goes to the page that sends a new one; any other reply goes
//   back to the page with the key.
[[nodiscard]] Step GetNextStep(Step step, profile_creation::Answer answer, Reply reply);

// The request a step makes; meaningful for the three steps that ask the service.
[[nodiscard]] profile_creation::Request GetStepRequest(Step step);

// --- The pages

// The first question, with its three answers: A, X and B.
inline constexpr const char *KEY_QUESTION = "DO YOU HAVE A RECOVERY KEY?";

inline constexpr size_t KEY_DIGITS = profile_creation::RECOVERY_KEY_DIGITS;
// The keyboard's input pattern for a key (ui.hpp, "Input patterns"): ten positions, no separator.
inline constexpr const char *KEY_PATTERN = "__________";

// Whether text can be a recovery key: ten digits (profile_creation::FieldKind::RECOVERY_KEY's check).
[[nodiscard]] bool IsKeyAllowed(std::string_view text);

// The pages' titles and buttons. Their rows' rules are profile_creation::GetPageState's.
inline constexpr const char *SEND_TITLE = "SEND RECOVERY KEY";
inline constexpr const char *SEND_BUTTON = "SEND KEY";
inline constexpr const char *RECOVER_TITLE = "RECOVER PROFILE";
inline constexpr const char *RECOVER_BUTTON = "RECOVER";

}  // namespace dash::profile_recovery
