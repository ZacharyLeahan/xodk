// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox Live profiles for a dashboard: creating an account at the service the console is set up for and storing it on
// the hard disk, recovering an existing account onto this console, and asking the service about a gamertag. Each is
// one request to the service's accounts service after a sign-in of the console alone, which Live runs by itself: no
// user is signed in, so none may be while a request runs. A request is stepped by live::Update and ends with an
// EventKind::PROFILE_REQUEST_DONE event; GetProfileRequestResult says how. The C API is <xodk/live/profiles.h>.
//
//     live::NewProfile profile;
//     profile.gamertag = "Somebody";
//     live::Result started = live::StartCreateProfile(profile);
//     ...each frame: live::Update(), then live::NextEvent until it returns false:
//     if (event.kind == live::EventKind::PROFILE_REQUEST_DONE && event.result == live::Result::SUCCESS)
//         live::GetNewProfile(&user);
//
// A service refuses a request with a code of its own (a name that is taken, a voucher it does not know): the result is
// then SERVICE_FAILED and GetProfileServiceCode has the code. Which code means what is the service's to say.
//
// A caller that only makes profile requests, as a dashboard does, needs this much of Live: a start call, live::Update
// once a frame until the request has ended, and live::Shutdown when it is done with profiles. The first start call
// takes the memory a sign-in runs on (the sign-in's objects, the consoles' sessions on the network's stack and about
// 6 KB for the request), which is kept between requests and freed by Shutdown alone; Shutdown also ends a request
// under way, and comes before the network is shut down. The network should be up before a start call: like
// StartSignIn, a start call that finds it not running starts it with the console's settings and waits up to 10
// seconds for a DHCP address, and answers NO_NETWORK when it does not come up.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <xodk/live/live.hpp>

namespace xodk::live {

// --- Creating a profile

// What a new account is asked for with. A profile needs the gamertag; which of the other fields a service wants is
// the service's to say. A service may accept a request without a gamertag as a registration request and answer with
// a code: such a request is sent as it is and stores nothing. Texts are UTF-8, and every one is copied by the call that takes it.
struct NewProfile {
    std::string_view gamertag;  // 1 to 15 bytes, stored as typed, whatever spelling the service keeps; empty: no profile

    // The pass code the stored profile asks for at each sign-in; none: no pass code. It stays on the console: the
    // service is never sent it.
    std::optional<std::array<PasscodeInput, PASSCODE_INPUTS>> passcode;

    std::string_view voucher;  // a code the service takes at sign-up, up to 25 characters

    uint64_t birthDate = 0;  // in 100 ns units since 1601 (a FILETIME)
    uint8_t countryId = 0;   // the service's number for the country
    std::string_view firstName;           // up to 63 characters
    std::string_view lastName;            // up to 63
    std::string_view street1;             // up to 127
    std::string_view street2;             // up to 127
    std::string_view district;            // up to 127
    std::string_view city;                // up to 63
    std::string_view state;               // up to 63
    std::string_view postalCode;          // up to 15
    std::string_view telephonePrefix;     // up to 11
    std::string_view telephoneNumber;     // up to 11
    std::string_view telephoneExtension;  // up to 11
    std::string_view email;               // up to 128

    // Payment details.
    std::string_view cardHolder;   // up to 63 characters
    std::string_view cardNumber;   // up to 23
    uint8_t cardTypeId = 0;        // the service's number for the kind of card
    uint64_t cardExpiry = 0;       // a FILETIME
    std::string_view bankCode;     // up to 63
    std::string_view branchCode;   // up to 63
    std::string_view checkDigits;  // up to 63

    bool operatorOffers = false;  // the person takes offers from the service's operator
    bool partnerOffers = false;   // and from its partners
};

// Starts creating an account and storing it as a profile of this console. SUCCESS: under way (a sign-in of up to 90
// seconds, then one request the service has 180 seconds to answer, sent once). Any other answer means that nothing
// was started and nothing was sent: BUSY (a sign-in is under way or stands, or a profile request runs),
// INVALID_ARGUMENT (a gamertag of more than 15 bytes, a text longer than its field, a pass code input that is none),
// NO_FREE_SLOT (the hard disk holds MAX_STORED_USERS profiles already: asked before the service is, so that no
// account is made that the console cannot store; a request without a gamertag is not asked this), NO_NETWORK,
// OUT_OF_MEMORY, or FAILED (the hard disk cannot be read,
// or the network's stack did not take Live's interface). Reads the disk.
[[nodiscard]] Result StartCreateProfile(const NewProfile &profile);

// --- Recovering a profile

// What proves to the service that an account is the person's: its gamertag with further texts. Which of them a
// service checks, and what it takes in each, is the service's to say: a service may take a recovery key or number of
// its own in cardNumber, and may answer a recovery that leaves it empty with a code that says a key is on its way, so
// that SERVICE_FAILED with that code is the expected end of a first step and a second recovery carries the key.
struct ProfileRecovery {
    std::string_view gamertag;  // 1 to 15 bytes; stored as typed

    // The pass code of the profile as this console stores it; none: no pass code. The service neither gets nor gives
    // one.
    std::optional<std::array<PasscodeInput, PASSCODE_INPUTS>> passcode;

    std::string_view telephonePrefix;     // up to 11 characters
    std::string_view telephoneNumber;     // up to 11
    std::string_view telephoneExtension;  // up to 11
    std::string_view postalCode;          // up to 15
    std::string_view cardHolder;          // up to 63
    std::string_view cardNumber;          // up to 23
};

// Starts recovering an account onto this console, as StartCreateProfile starts a creation and with the same answers,
// but for NO_FREE_SLOT: a console whose slots are all taken is refused only when it holds no profile with this
// gamertag (compared byte by byte, the case of ASCII letters ignored), since a profile of the recovered account is
// replaced in its slot. When the service then answers with a user the full console does not hold, the request ends
// STORAGE_FAILED. When the service has answered with the account, the console's kept sign-in tickets are cleared
// (ClearKeptTickets), whether the profile could be stored or not.
[[nodiscard]] Result StartRecoverProfile(const ProfileRecovery &recovery);

// --- Asking about a gamertag

inline constexpr size_t MAX_GAMERTAG_NAMES = 8;

// Starts asking the service to reserve a gamertag for this console before a profile is created with it. The request's
// result is the service's answer: SUCCESS, or SERVICE_FAILED with its code. With SUCCESS the service may name up to
// MAX_GAMERTAG_NAMES gamertags (GetGamertagNames) and a code above zero (GetProfileServiceCode); what the names and
// such a code mean, and how long a reservation lasts, is the service's to say. Started and refused as
// StartCreateProfile, without its look at the hard disk.
[[nodiscard]] Result StartCheckGamertag(std::string_view gamertag, uint8_t countryId = 0);

// --- A request's end

// The state of the profile request: RUNNING while one is under way, else how the last one ended; SUCCESS before any
// request. A start call that was refused leaves it as it was.
//
//     SUCCESS              a creation or a recovery stored the profile (GetNewProfile); a gamertag check was answered
//     SERVICE_FAILED       the service answered with a failure code of its own: GetProfileServiceCode has the number.
//                          A service may use such a code for an answer that is no error to the person (a request it
//                          took and will answer by other means): what a code means is the service's to say, and the
//                          caller's to know. Nothing was stored
//     INVALID_REPLY        the service's reply was not understood: a code that is not bare hexadecimal digits, a
//                          failure status without a code, an account's record that is cut short, has the user id 0
//                          or a key of zeros, or an account in answer to a creation that named no gamertag.
//                          Nothing was stored; GetProfileServiceCode has 0x80004005, or
//                          0x8007042A for the status, for a log only
//     CONSOLE_NOT_REGISTERED
//                          the service does not know this console or refused its keys, and gives it no machine
//                          account: a service with a registration interface is told of the console first
//                          (registration.hpp)
//     CLOCK_SKEW           the service refuses the console's date and time, and setting the clock from the service's
//                          answer did not help: the date and time need setting by hand
//     SERVICE_UNREACHABLE, SERVICE_NOT_GRANTED, CONNECTION_LOST, NO_NETWORK, SERVERS_BUSY
//                          the sign-in of the console or the accounts service's gateway could not be reached, or
//                          the connection ended under the request
//     TIMED_OUT            the service did not finish its answer in 180 seconds
//     STORAGE_FAILED       the service made or returned the account, and the console did not store it: the hard disk
//                          refused, or its last free slot was taken between the start and the reply. The account is
//                          at the service and not on the console; recovering it is the way to it
//     CANCELLED            CancelProfileRequest ended it
//
// NO_FREE_SLOT is never a request's end: only a start call answers it, before anything is sent.
[[nodiscard]] Result GetProfileRequestResult();

// The service's own 32-bit code for the profile request that ended last: its failure code after SERVICE_FAILED
// (0x80004005 for a reply that was not understood), a code above zero it added to a gamertag check, else 0; 0 again
// when the next profile request starts. It is a profile request's alone: GetServiceCode, the sign-in's, never has it.
[[nodiscard]] uint32_t GetProfileServiceCode();

// The profile the last creation or recovery stored, as GetStoredUsers lists it from then on. False, with user all
// zeros, when the last request stored none.
[[nodiscard]] bool GetNewProfile(StoredUser *user);

// A gamertag the service named, with its terminating zero.
using GamertagName = std::array<char, GAMERTAG_BYTES + 1>;

// The gamertags the last gamertag check was answered with, into names; returns how many there are (0 to
// MAX_GAMERTAG_NAMES).
[[nodiscard]] size_t GetGamertagNames(std::span<GamertagName> names);

// Ends the profile request under way without an event: its result is CANCELLED. A creation or a recovery that had
// reached the service may have made or recovered the account there all the same. A console account request
// (StartConsoleAccountRequest, live.hpp) runs in a profile request's place, so this ends one too, as
// CancelConsoleAccountRequest does, and GetConsoleAccountRequestResult is then CANCELLED. Nothing when none runs.
void CancelProfileRequest();

}  // namespace xodk::live
