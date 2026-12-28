// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ADD on the XBOX LIVE tab: a profile at the active service (<xodk/live/profiles.hpp>) in two paths, because the
// service's operator approves each account. Without a registration key, a registration is requested with an e-mail
// address (typed twice), and the operator e-mails a key once it is approved; with a key, the profile is created with
// a gamertag and the key. Each path is one page of fields with a button. Here are the flow's parts on plain values:
// the steps and what each answer leads to, the pages' rules for what was typed, and what the screen says of how a
// request ended, with the one table of the service's codes, so they are tested on the PC (tests/xodk_dash_host).
// main.cpp runs the steps and talks to the service; RECOVER (profile_recovery.hpp) shares the checks and the texts.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <xodk/live/live.hpp>
#include <xodk/live/registration.hpp>

namespace dash::profile_creation {

// --- The steps

// The two paths, chosen by the answer to DO YOU HAVE A REGISTRATION KEY?
enum class Path : uint8_t {
    REQUEST,   // no key: a registration is requested with an e-mail address
    COMPLETE,  // a key: the profile is created with a gamertag and the key
};

enum class Step : uint8_t {
    ASK_KEY,      // DO YOU HAVE A REGISTRATION KEY? is asked
    PAGE,         // the path's page: its fields are typed and its button pressed
    REQUESTING,   // REQUEST: the service is asked for a registration; B cancels
    REGISTERING,  // COMPLETE: the console is registered with the key; B cancels
    CREATING,     // COMPLETE: the profile is created; B cancels
    DONE,         // the flow is over: the profile was created, the registration requested, or the flow left
};

// What a step ended with.
enum class Answer : uint8_t {
    ACCEPTED,  // yes; the page's button; a request that succeeded
    DECLINED,  // no
    REJECTED,  // a request that did not: refused by the service, or failed
    BACK,      // B: the question or the page was left
};

// The path the answer to the first question chooses: yes has a key.
[[nodiscard]] Path ChoosePath(Answer answer);

// The step after step on path: the first question's yes and no go to the path's page and its B leaves the flow; the
// page's button asks the service (for a registration, or to register the console) and its B goes back to the
// question; a registered console goes on to the creation; a request for a registration that was taken and a profile
// that was created end the flow; and any request that did not succeed goes back to the page, where the texts are
// kept for another try (a refused gamertag does not use up the key).
[[nodiscard]] Step GetNextStep(Step step, Path path, Answer answer);

// The request a step makes (Request, below); meaningful for the three steps that ask the service.
enum class Request : uint8_t;
[[nodiscard]] Request GetStepRequest(Step step);

// The first question, and its three answers: A, X and B.
inline constexpr const char *KEY_QUESTION = "DO YOU HAVE A REGISTRATION KEY?";

// --- The pages

inline constexpr size_t MOST_GAMERTAG_CHARACTERS = 15;
inline constexpr size_t MOST_EMAIL_BYTES = 128;
// A key, ADD's registration key and RECOVER's recovery key alike, has a card number's form: 16 digits in four groups.
// KEY_PATTERN is the keyboard's input pattern for it (ui.hpp, "Input patterns"), on the number layout: the keyboard
// writes the dashes. KEY_LENGTH is the most characters the field takes, the pattern's length.
inline constexpr size_t KEY_DIGITS = 16;
inline constexpr size_t KEY_LENGTH = 19;
inline constexpr const char *KEY_PATTERN = "____-____-____-____";

// The key as a request carries it, from the field's text: its digits alone, without the dashes the keyboard wrote and
// without spaces; with withDashes, its four groups with dashes between them.
[[nodiscard]] std::string FormatKey(std::string_view text, bool withDashes = false);

// The pages' titles and buttons.
inline constexpr const char *CREATE_TITLE = "CREATE PROFILE";
inline constexpr const char *CREATE_BUTTON = "CREATE";
inline constexpr const char *REQUEST_TITLE = "REQUEST REGISTRATION";
inline constexpr const char *REQUEST_BUTTON = "REQUEST";

// What a row of a page holds, ADD's and RECOVER's.
enum class FieldKind : uint8_t {
    GAMERTAG,            // 1 to 15 letters, digits, spaces and underscores, the first a letter or a digit, no space at
                         // the end and no two together: the service's rule, checked here to save a round trip
    EMAIL,               // printable ASCII without spaces, at most 128 bytes, one @ with a name before it and a dot
                         // after it that neither follows the @ directly nor ends the text
    EMAIL_CONFIRMATION,  // the EMAIL row's address again, the case of letters ignored
    REGISTRATION_KEY,    // a key (KEY_DIGITS digits, its dashes aside), told as the registration key when it is missing
    RECOVERY_KEY,        // the same key, told as the recovery key
};

// What a field looks like, for the line under the rows while the field is empty and highlighted: "NAME@DOMAIN".
[[nodiscard]] const char *GetFieldHint(FieldKind kind);

// Why text does not pass its field's check, the first cause that holds: "GAMERTAG: NO DOUBLE SPACE", "KEY: 7 OF 12
// CHARACTERS"; "GAMERTAG NEEDED" for no text; empty for text that passes. An EMAIL_CONFIRMATION is compared with
// email, the page's EMAIL row.
[[nodiscard]] std::string GetFieldProblem(FieldKind kind, std::string_view text, std::string_view email = {});

[[nodiscard]] bool IsGamertagAllowed(std::string_view text);
[[nodiscard]] bool IsEmailAllowed(std::string_view text);
[[nodiscard]] bool IsKeyAllowed(std::string_view text);

// A row's kind and its text.
struct FieldText {
    FieldKind kind;
    std::string_view text;
};

// What a page shows under its rows, and whether its button can be pressed.
struct PageState {
    std::string line;       // empty for none
    bool isHint = false;    // the line says what a field looks like (dim), not what is wrong (the warning colour)
    bool complete = false;  // every field passes its check: the button can be pressed
};

// The page's state for its fields as they are, with the row selected highlighted (the button's number: none). While
// the highlighted field is empty the line is its hint; else it is the first field's problem, in the rows' order.
[[nodiscard]] PageState GetPageState(std::span<const FieldText> fields, int selected);

// --- How a request ended

// The requests ADD and RECOVER make, in the order a flow makes them: the sealed ones of the service's registration
// interface (<xodk/live/registration.hpp>), then a profile request of its accounts service (profiles.hpp).
enum class Request : uint8_t {
    REGISTRATION_REQUEST,   // ADD without a key: a registration is asked for with an e-mail address
    RECOVERY_KEY_REQUEST,   // RECOVER without a key: a recovery key is asked for with a gamertag
    CONSOLE_REGISTRATION,   // ADD with a key: the console is registered with the registration key
    RECOVERY_REGISTRATION,  // RECOVER with a key: the console is registered with the gamertag and the recovery key
    CREATION,               // the profile is created with the gamertag and the registration key
    RECOVERY,               // the profile is recovered with the gamertag and the recovery key
};

// The wait's title while a request runs: "REGISTERING CONSOLE...", "CREATING PROFILE...".
[[nodiscard]] const char *GetWaitTitle(Request request);

// The accounts service's refusal codes, by what they mean: its operator's list.
inline constexpr uint32_t CODE_REQUEST_NOT_READABLE = 0x80154010;
inline constexpr uint32_t CODE_GAMERTAG_NOT_ALLOWED = 0x80154011;
inline constexpr uint32_t CODE_GAMERTAG_TAKEN = 0x80154012;  // also a name another pending registration holds
inline constexpr uint32_t CODE_ACCOUNT_NOT_STORED = 0x80154013;
inline constexpr uint32_t CODE_EMAIL_NOT_VALID = 0x80154014;  // missing, or not an address
inline constexpr uint32_t CODE_KEY_NOT_KNOWN = 0x80154020;    // unknown, or not the key for this gamertag
inline constexpr uint32_t CODE_KEY_USED = 0x80154021;
inline constexpr uint32_t CODE_KEY_EXPIRED = 0x80154023;
inline constexpr uint32_t CODE_TOO_MANY_REQUESTS = 0x80154031;
inline constexpr uint32_t CODE_RECOVERY_KEY_WRONG = 0x80154032;
inline constexpr uint32_t CODE_RECOVERY_KEY_EXPIRED = 0x80154033;
inline constexpr uint32_t CODE_NO_SUCH_ACCOUNT = 0x80154002;
inline constexpr uint32_t CODE_RECOVERY_NUMBER_WRONG = 0x80151009;

// How a request ended, as the screen tells it apart.
enum class Outcome : uint8_t {
    SENT,                    // the service took a request for a registration or for a recovery key
    KEY_SENT,                // a request for a registration: the service says the key is on its way
    KEY_SENT_AGAIN,          // and that it is a new key for an address it knows, the key sent before revoked
    REGISTERED,              // the service holds the console's keys: the flow goes on, and nothing is shown
    CREATED,
    RECOVERED,
    SERVICE_REFUSED,         // the service answered with a code of its own (a sealed request: an HTTP status)
    KEY_REFUSED,             // the service does not take the registration key or the recovery key
    CONSOLE_KEYS_REFUSED,    // the service knows this console's serial number with other keys
    THROTTLED,               // too many requests
    TOO_SOON,                // a request for a registration moments after the one before: the service names the wait
    FIELD_REFUSED,           // the service found the address, the gamertag or another field malformed
    CONSOLE_NOT_REGISTERED,  // the service does not know this console or refused its keys
    CLOCK_SKEW,              // the service refuses the console's date and time, and the SDK could not set the clock from it
    NO_FREE_SLOT,            // the console holds eight profiles
    NO_NETWORK,
    SERVICE_UNREACHABLE,     // the service's servers did not answer, or dropped the console
    TIMED_OUT,
    STORAGE_FAILED,          // the hard disk refused
    BUSY,                    // a sign-in is under way
    CANCELLED,               // B during the wait
    INVALID_REPLY,           // the service's reply was not understood
    NO_CONSOLE_CREDENTIALS,  // the console has no serial number and keys of its own to register: the facts say why
    NO_SERVICE_ADDRESS,      // the dash knows no registration address for the service
    FAILED,                  // anything else: told in the SDK's own words, with the codes there are
};

// How a request's start or end reads on the screen, for every result Live has: its success is the request's own, the
// ends with a text of their own are named, and any other is FAILED. A request for a registration also reads by what
// the service said of it (live::GetRegistrationRequestOutcome): a key that was sent, sent again, or a request that
// came too soon; a service that says nothing, or that it waits for its operator's approval, reads SENT as before.
[[nodiscard]] Outcome FindOutcome(Request request, xodk::live::Result result,
                                  xodk::live::RegistrationOutcome said = xodk::live::RegistrationOutcome::UNKNOWN);

// The fixed words of a request for a registration's ending, as the keys the screen's translator is asked
// (ui::Translate); "%s" is where the address or the seconds go.
inline constexpr const char *KEY_SENT_PATTERN = "REGISTRATION KEY SENT TO %s";
inline constexpr const char *KEY_SENT_AGAIN_TEXT = "NEW KEY SENT AND OLD KEY REVOKED";
inline constexpr const char *KEY_AFTER_APPROVAL_TEXT = "KEY WILL BE E-MAILED AFTER APPROVAL";
inline constexpr const char *COME_BACK_TEXT = "COME BACK HERE WITH THE KEY";
inline constexpr const char *TOO_SOON_PATTERN = "REQUEST TOO SOON - WAIT %sS";
inline constexpr const char *TOO_SOON_TEXT = "REQUEST TOO SOON";

// The translation of one of those words, or the word itself.
using Translate = std::string_view (*)(std::string_view english);

// What a request's end leaves to tell beside its outcome. No key is among it, and the address only for the notice
// that names where a key was sent: no log line takes it.
struct RequestFacts {
    uint32_t serviceCode = 0;        // the accounts service's code, or a sealed request's HTTP status
    uint32_t detailCode = 0;         // the sign-in's detail code (live::Diagnostics)
    int32_t ticketServerError = 0;   // and the Kerberos error that ended it
    xodk::live::ConsoleCredentialsStatus console{};  // why the console has no credentials, for NO_CONSOLE_CREDENTIALS
    std::string_view description;    // Live's own words for the result (live::DescribeResult)
    uint32_t retrySeconds = 0;       // TOO_SOON: the seconds the service asks to wait; 0 when it named none
    std::string_view email;          // KEY_SENT: the address the request was made with, as typed
    float lineWidth = 0;             // KEY_SENT: the width the notice's title has for one line, as measure measures;
    float (*measure)(std::string_view text) = nullptr;  // without measure the address is never shortened
    Translate translate = nullptr;   // the screen's translator; null: English
};

// What a request's success is: SENT for the two that ask for a key, REGISTERED for the console's registration,
// CREATED and RECOVERED for the profile requests.
[[nodiscard]] Outcome GetSuccess(Request request);

// Whether the outcome is one of those successes, told as information and not as a failure.
[[nodiscard]] bool IsInformation(Outcome outcome);

// The notice's title for a request's outcome: "PROFILE NAME CREATED", "REQUEST SENT", or what went wrong in a few
// words, by the request where the same outcome means another thing (a refused key is the registration key or the
// recovery key). A refusal's code (serviceCode) is named from the table in profile_creation.cpp for a profile
// request; one that is not in it reads "SERVICE REFUSED (0x8015ABCD)", and a sealed request's HTTP status "SERVICE
// REFUSED (HTTP 500)". The words alone, in English: a sent key reads "REGISTRATION KEY SENT" without its address
// (the activity log's form; ComposeNotice names the address), and a request that came too soon "REQUEST TOO SOON"
// without its wait (DescribeFailure names it).
[[nodiscard]] std::string DescribeOutcome(Request request, Outcome outcome, uint32_t serviceCode, std::string_view gamertag);

// The line or two under that title, for the few outcomes whose title does not say it all ("VALID 15 MINUTES"; under
// REQUEST SENT, "KEY WILL BE E-MAILED AFTER APPROVAL" and "COME BACK HERE WITH THE KEY"; under a key that was sent,
// the second of those alone); empty for the others. The lines of a request for a registration go through translate.
[[nodiscard]] std::string DescribeAdvice(Request request, Outcome outcome, Translate translate = nullptr);

// "REGISTRATION KEY SENT TO person@example.com": pattern (KEY_SENT_PATTERN or its translation) with the address as
// typed in place of its "%s". When the line is wider than width, as measure measures it, the address is cut to its
// longest start that fits with ".." after it. Without measure, or without an address that can be cut to fit, the
// line is the pattern with the whole address.
[[nodiscard]] std::string FormatKeySent(std::string_view pattern, std::string_view email, float width, float (*measure)(std::string_view text));

// What went wrong, in a few words, for every outcome that is no success: DescribeOutcome's words, but the precise
// case for a console without credentials ("CONSOLE SERIAL IS NOT 12 DIGITS"), Live's own words for FAILED
// ("FAILED: OUT OF MEMORY") and the wait of a request that came too soon ("REQUEST TOO SOON - WAIT 42S", the seconds
// as digits; "REQUEST TOO SOON" when the service named none). It is never empty and never a bare "failed".
[[nodiscard]] std::string DescribeFailure(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag);

// The numbers a failure leaves, for the line under a FAILED notice and for the log: "STATUS 0 CODE 0x80004005 DETAIL
// 0x00000000 KDC 0" (a sealed request's HTTP status, the accounts service's code, the sign-in's detail code and the
// ticket server's error).
[[nodiscard]] std::string DescribeCodes(Request request, const RequestFacts &facts);

// The step a request is, for the log ("console registration", "profile creation"), and the title of the notice when
// it failed ("CONSOLE REGISTRATION FAILED", "PROFILE NOT CREATED").
[[nodiscard]] const char *GetStepName(Request request);
[[nodiscard]] const char *GetFailureTitle(Request request);

// What a notice shows.
struct Notice {
    std::string title;
    std::string detail;      // lines parted by line ends; empty for none
    bool keepsCase = false;  // the title holds an address as it was typed: drawn as written, not in capitals
};

// The notice of a request's end. A success: its words, and the advice under them; a key that was sent names the
// address it went to, shortened to the title's line (FormatKeySent). A cancelled request: CANCELLED. Any other end:
// the title says which step failed, and the lines under it what went wrong, the advice when there is some, and for
// FAILED the codes. A reason that is the title's own words is left out: the title says it alone.
[[nodiscard]] Notice ComposeNotice(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag);

// The activity log's line for a request for a registration or a recovery key that the service took, in the screen's
// words without an address: "Xbox Live registration: REGISTRATION KEY SENT".
[[nodiscard]] std::string FormatSuccessLog(Request request, Outcome outcome, std::string_view gamertag);

// The activity log's line for a step that failed: the step, Live's words for the result, what the screen said and the
// codes. No key and no address is in it.
[[nodiscard]] std::string FormatFailureLog(Request request, Outcome outcome, const RequestFacts &facts, std::string_view gamertag);

}  // namespace dash::profile_creation
