// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Registering the console at a service over the service's own web interface, for a service that gives a console no
// machine account through a sign-in: the dash's set-up of the console's account turns to it once the service has
// refused the console or does not know it. One mechanism serves every such service; what differs between them is a
// row of the table here, found by the service's domain: where the request goes and how its fields and the reply's are
// named. The request is one HTTPS POST of a JSON object with values of the console (of its serial number, its network
// card's address, its online key as the EEPROM holds it, its hard-disk key and the gamertags of the service's
// profiles on the console, the ones the service's row names); the reply gives the machine account's key and id, or,
// for a service whose row names none, its status alone, and the account then comes from a sign-in's own request. Here are the decision, the
// request's and the reply's forms, the steps after a reply and the texts, on plain values, so they are tested on the
// PC (tests/xodk_dash_host); main.cpp reads the console's values, makes the call on a thread of its own and runs the
// steps. The two keys are never part of a text that is logged or shown.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/live.hpp>
#include "live_profiles.hpp"

namespace dash::console_registration {

// --- The services

// What a member of the request's body holds.
enum class Value : uint8_t {
    NONE,             // no member: ends a row's list
    SERIAL_NUMBER,    // the 12 characters
    NETWORK_ADDRESS,  // six pairs of hexadecimal digits with colons between
    ONLINE_KEY,       // as the EEPROM holds it: 32 hexadecimal digits
    HARD_DISK_KEY,    // 32 hexadecimal digits
    GAMERTAGS,        // an array of strings: the service's profiles on the console
};

struct Member {
    Value value = Value::NONE;
    const char *name = nullptr;
};

inline constexpr size_t MOST_MEMBERS = 5;

// How a service takes the registration.
struct Endpoint {
    std::string_view domain;  // the service's, as its profiles hold it
    const char *host;         // HTTPS, verified against the certificate authorities beside the dash
    uint16_t port;
    const char *path;
    std::array<Member, MOST_MEMBERS> members;  // the body's members, in its order
    bool upperCaseHex;        // the keys' hexadecimal digits are capitals
    // The reply's members at its top level: the machine account's key (32 hexadecimal digits), and its id under one of
    // two names. Null for a service whose reply gives no account: its status alone counts, and the account comes from
    // the console account request that follows.
    const char *machineKeyName;
    const char *machineIdName;
    const char *otherMachineIdName;
    int keysRejectedStatus;          // the status that says the console's values were refused
    const char *rejectionTextsName;  // the reply's member that holds the refusal's texts, or null
    int tooManyRequestsStatus;       // the status that says to try later, or 0 for a service without one
    std::string_view realm;          // the realm the service's machine accounts use
    // What the service does not take, so that nothing is sent: a hard-disk key of zeros, a serial number that is not
    // 12 digits.
    bool needsHardDiskKey;
    bool needsSerialDigits;
    // How long the last console account request waits when the one after a registration was still refused and the
    // reply gave no account to store: the registration may take a moment to count.
    uint32_t proofWaitMilliseconds;
};

// The switch for the whole mechanism: off, no registration is ever asked for.
inline constexpr bool ENABLED = true;

// The service's row, by its domain without regard to case; null for a service that has none.
[[nodiscard]] const Endpoint *FindEndpoint(std::string_view domain);

// Whether the set-up turns to the registration: the mechanism is on, the service has a row, the set-up's request ended
// with the service refusing or not knowing the console, and this set-up has not asked yet.
[[nodiscard]] bool NeedsRegistration(std::string_view serviceDomain, xodk::live::Result setupResult, bool alreadyAsked);

// --- The request

inline constexpr size_t SERIAL_NUMBER_CHARACTERS = 12;

// The console's four values, as the kernel gives them.
struct ConsoleValues {
    std::array<char, SERIAL_NUMBER_CHARACTERS> serialNumber{};
    std::array<uint8_t, 6> networkAddress{};
    std::array<uint8_t, 16> storedOnlineKey{};  // as the EEPROM holds it
    std::array<uint8_t, 16> hardDiskKey{};
};

enum class Outcome : uint8_t;

// What of the console the service does not take, by its row, so that the call is never made: HARD_DISK_KEY_NOT_TAKEN
// or SERIAL_NUMBER_NOT_TAKEN; REGISTERED for a console whose values the row has nothing against.
[[nodiscard]] Outcome CheckConsole(const Endpoint &endpoint, const ConsoleValues &console);

// The gamertags of the stored profiles whose domain is the service's, in the console's order: the service is told of
// its own profiles alone.
[[nodiscard]] std::vector<std::string> ListGamertags(const std::vector<live_profiles::Profile> &profiles, std::string_view serviceDomain);

// The request's body: a JSON object with the row's members in the row's order: the serial number as its 12
// characters, the network address as six pairs of hexadecimal digits with colons between, each key as 32 hexadecimal
// digits (lower-case, or capitals where the row says so), and the gamertags as an array of strings (empty for none).
[[nodiscard]] std::string BuildBody(const Endpoint &endpoint, const ConsoleValues &console, const std::vector<std::string> &gamertags);

// The whole request: the POST's head, with the dash's own User-Agent ("XODK-Dash/" and its version), and the body.
[[nodiscard]] std::string BuildRequest(const Endpoint &endpoint, std::string_view dashVersion, std::string_view body);

// --- The reply

enum class Outcome : uint8_t {
    REGISTERED,                // 200, with the machine account's key and id where the service's reply gives them
    KEYS_REJECTED,             // the service refused the console's values
    TOO_MANY_REQUESTS,         // the service says to try later
    HARD_DISK_KEY_NOT_TAKEN,   // nothing was sent: the service takes no hard-disk key of zeros
    SERIAL_NUMBER_NOT_TAKEN,   // nothing was sent: the service takes a serial number of 12 digits alone
    NOT_REACHABLE,             // no connection, or no reply in time
    CERTIFICATE_NOT_ACCEPTED,  // the server's certificate did not verify
    OTHER_STATUS,              // any other status
    REPLY_NOT_UNDERSTOOD,      // 200 without a key and an id that read
    CANCELLED,
    CERTIFICATES_NOT_READABLE, // nothing was sent: the certificate list could not be read from the dash's own XBE (the
                               // XBE was replaced while the dash runs: the dash is to be started again)
};

struct Reply {
    Outcome outcome = Outcome::NOT_REACHABLE;
    int status = 0;
    uint64_t machineId = 0;
    std::array<uint8_t, 16> machineKey{};
    std::string machineName;  // "SN." and the console's serial number: set by the call, which knows the serial number
    std::string rejection;    // the first text the service gave with a refusal, when it is short; else empty
};

// The longest text of a service's own that the activity log repeats.
inline constexpr size_t MOST_REJECTION_CHARACTERS = 48;

// The status of a reply's first line ("HTTP/1.1 200 OK"), or 0 for text that starts with none.
[[nodiscard]] int ParseStatus(std::string_view reply);

// What a whole reply (head, empty line, body) says. Where the row names the account's members, the id is taken as a
// number, or as a string of decimal digits or of hexadecimal digits with "0x" before them; the profiles the reply
// may list are not read: the console's stay as they are. A refusal's texts are read where the row names their member:
// an object's values or an array's elements, each a string or a list of strings; the first is kept when it is short.
[[nodiscard]] Reply ParseReply(const Endpoint &endpoint, std::string_view reply);

// --- The steps

// The set-up's steps around a registration.
enum class Step : uint8_t {
    SETTING_UP,     // the console account request
    REGISTERING,    // the service's web interface is asked
    SETTING_UP_AGAIN,  // the request again: the service should know the console now
    PROVING,        // the reply's account was stored: the request once more, as the proof
    DONE,
};

// What a step ended with: a request's result, or a registration's outcome.
struct StepEnd {
    xodk::live::Result result = xodk::live::Result::SUCCESS;
    Outcome outcome = Outcome::REGISTERED;
};

// The step after step. A set-up that ends with the service refusing the console goes on to the registration when
// NeedsRegistration says so, else it is done. A registration that registered the console runs the set-up again; any
// other outcome is the end. A second set-up that is refused again leads to one more request, the proof: of the
// reply's account, stored first (storesAccount), where the service's reply gives one; else of the registration
// itself, after the row's wait (waitMilliseconds). Every other end, and the proof's, is the end.
struct Next {
    Step step = Step::DONE;
    bool storesAccount = false;
    uint32_t waitMilliseconds = 0;
};
[[nodiscard]] Next GetNextStep(Step step, const StepEnd &end, std::string_view serviceDomain);

// --- The texts

// The veil's text while the service is asked: "REGISTERING CONSOLE WITH XB LIVE...", with the service's name as the
// tab shows it, in capitals.
[[nodiscard]] std::string FormatBusyText(std::string_view serviceName);

// The activity log's line as the service is asked, and for each outcome: "registering this console with XB LIVE",
// "XB LIVE registered this console", "XB LIVE rejected this console's keys", "XB LIVE's registration not reachable",
// "XB LIVE's certificate not accepted", "XB LIVE's registration answered 503", "XB LIVE's registration reply not
// understood", "registration with XB LIVE cancelled"; with a short text of the service's own for a refusal,
// "INSIGNIA: " and the text; "INSIGNIA: too many requests, try later"; "INSIGNIA does not take this console's hard
// disk key", "... serial number". No value of the console is in any of them.
[[nodiscard]] std::string DescribeStart(std::string_view serviceName);
[[nodiscard]] std::string DescribeOutcome(const Reply &reply, std::string_view serviceName);

// The line for a service that registered the console and still gave it no account at the last request: "INSIGNIA
// accepted the registration and gave no account yet".
[[nodiscard]] std::string DescribeNoAccountYet(std::string_view serviceName);

}  // namespace dash::console_registration
