// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A service's sealed registration interface, for a dashboard: console registration and the two requests that come
// before a console is known to the service. An online service that gives a machine account only to consoles whose
// keys it holds is told a console's keys before the console's first sign-in, and may want a key of its own for that,
// which a person asks for first. The order a dashboard uses:
//
//     1. StartRegistrationRequest (a new person: an e-mail address) or StartRecoveryKeyRequest (a person with an
//        account: the gamertag). The service sends the person a registration key or a recovery key by other means.
//     2. StartConsoleRegistration with that key: the service learns the console.
//     3. StartCreateProfile or StartRecoverProfile (profiles.hpp), whose sign-in of the console now gets its machine
//        account. Before step 2 they end CONSOLE_NOT_REGISTERED.
//
// Each of the three is one HTTP/1.1 POST over plain TCP to an address of the service, sent once, with 20 seconds for
// its reply. Its JSON body holds a small JSON text sealed under the service's RSA public key, so that the service
// alone can read it: AES-256-GCM under a key made for the request, and that key under RSA-OAEP with SHA-256. The
// console's keys leave Live in no other form and are in no log line, and neither is a key or an address the person
// typed. A request is stepped by live::Update and ends with an EventKind::REGISTRATION_REQUEST_DONE event;
// GetRegistrationRequestResult says how, from the reply's status alone, and GetRegistrationRequestOutcome what a
// service that says so did with a request for a registration. One request of the three runs at a time.
// None needs a sign-in, a stored profile or a console the service knows; a sign-in or a profile request may run beside
// it. The C API is <xodk/live/registration.h>.
//
//     live::ConsoleRegistration registration;
//     registration.service.host = "register.example.org";
//     registration.service.path = "/console";
//     registration.service.publicKey = serviceKey;          // PEM or DER
//     registration.registrationKey = typedKey;
//     live::Result started = live::StartConsoleRegistration(registration);
//     ...each frame: live::Update(), then live::NextEvent until it returns false

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <xodk/live/live.hpp>

namespace xodk::live {

// --- The service

// Where a request goes, and whom it is sealed for. The texts and the key are copied by the call that takes them.
struct RegistrationService {
    std::string_view host;                 // the service's host: a name or an IPv4 address in text, up to 255 bytes
    uint16_t port = 80;
    std::string_view path;                 // the request's path, from its slash on, up to 255 bytes
    std::span<const std::byte> publicKey;  // the service's RSA public key of 2048 bits: DER, or PEM text
};

// The most bytes of a text a request carries: a key, an e-mail address.
inline constexpr size_t MAX_REGISTRATION_TEXT_BYTES = 128;

// --- The console's credentials

// Whether this console has credentials of its own to register, and when not, why.
enum class ConsoleCredentials : uint8_t {
    OK,                        // a serial number of twelve digits and an online key
    DEVELOPMENT_KIT,           // the kernel reports a development kit, which signs in with nothing of its own
    EEPROM_UNREADABLE,         // the kernel could read neither the serial number nor the online key: kernelStatus
    SERIAL_NUMBER_UNREADABLE,  // the kernel could not read the serial number: kernelStatus
    SERIAL_NUMBER_NOT_DIGITS,  // the serial number is not twelve digits: serialNumberCharacters, serialNumberHasNonDigits
    ONLINE_KEY_UNREADABLE,     // the kernel could not read the online key: kernelStatus
};

[[nodiscard]] const char *DescribeConsoleCredentials(ConsoleCredentials credentials);

// The console's credentials as StartConsoleRegistration finds them. No part of a key or of the serial number is in it.
struct ConsoleCredentialsStatus {
    ConsoleCredentials credentials;
    uint32_t kernelStatus;          // the kernel's status of the read that failed (an NTSTATUS), else 0
    uint8_t serialNumberCharacters; // how many characters the serial number has before its first zero byte: 0 to 12
    bool serialNumberHasNonDigits;  // one of them is no digit
    bool hardDiskKeyIsZero;         // the hard-disk key is all zeros, as on a console whose disk is not locked (a
                                    // development kit): no obstacle, and what the console stores is protected by a
                                    // key anybody can work out
};

// Says whether StartConsoleRegistration would find credentials on this console, and why not: what a screen shows in
// place of NO_CONSOLE_CREDENTIALS alone. It reads the kernel's values and needs no network.
[[nodiscard]] ConsoleCredentialsStatus GetConsoleCredentialsStatus();

// --- The requests

// Asks the service for a registration: the service records the address and answers the person by other means.
struct RegistrationRequest {
    RegistrationService service;
    std::string_view email;  // 1 to MAX_REGISTRATION_TEXT_BYTES bytes
};

// Asks the service to send the recovery key of an account to the address the account has.
struct RecoveryKeyRequest {
    RegistrationService service;
    std::string_view gamertag;  // 1 to 15 bytes
};

// Tells the service the console's serial number, hard-disk key, online key and Ethernet address, as the console's
// EEPROM holds them once decrypted (the online key still wrapped: the service unwraps it as the console does), with
// what entitles the console to be known: a registration key, or a gamertag with its recovery key. Each of the three texts may be
// empty and is then not sent; which of them a service wants is the service's to say.
struct ConsoleRegistration {
    RegistrationService service;
    std::string_view registrationKey;  // up to MAX_REGISTRATION_TEXT_BYTES bytes
    std::string_view gamertag;         // up to 15 bytes
    std::string_view recoveryKey;      // up to MAX_REGISTRATION_TEXT_BYTES bytes
};

// Each starts its request. SUCCESS: under way. Nothing was started and nothing was sent for BUSY (one of the three runs),
// INVALID_ARGUMENT (no host or path, one that is too long or holds a blank, a path without its slash, port 0, a key
// that is not an RSA key of 2048 bits, a text that is missing or too long), NO_NETWORK, OUT_OF_MEMORY or FAILED
// (random bytes could not be had). StartConsoleRegistration also answers NO_CONSOLE_CREDENTIALS, for a console that
// signs in with nothing of its own and so has nothing to register: a console its kernel reports as a development kit,
// or one without an online key or a serial number of twelve digits. A hard-disk key of zeros is sent as it is. GetConsoleCredentialsStatus says which, and so
// does a line of the log (LogLevel::STATES). Like StartSignIn each starts the network when it is not
// running, with the console's settings, which waits up to 10 seconds for a DHCP address.
[[nodiscard]] Result StartRegistrationRequest(const RegistrationRequest &request);
[[nodiscard]] Result StartRecoveryKeyRequest(const RecoveryKeyRequest &request);
[[nodiscard]] Result StartConsoleRegistration(const ConsoleRegistration &registration);

// --- A request's end

// The state of the request: RUNNING while one is under way, else how the last one ended; SUCCESS before any.
//
//     SUCCESS               the service answered 200: it recorded the request, or holds this console's keys. A
//                           request for a recovery key is answered 200 whether the gamertag exists or not
//     KEY_REFUSED           403: the service does not take the registration key or the recovery key
//     CONSOLE_KEYS_REFUSED  401: the service knows this console's serial number with other keys
//     THROTTLED             429: too many requests
//     FIELD_REFUSED         422: the service refused a field of the request (INVALID_ARGUMENT is only ever a start
//                           call's answer to the caller's own arguments)
//     SERVICE_FAILED        any other status, 400 (the service could not read the request) among them:
//                           GetRegistrationRequestStatus has it
//     INVALID_REPLY         what came back is no HTTP reply
//     SERVICE_UNREACHABLE   the host's name has no address, or the host took no connection
//     CONNECTION_LOST       the connection ended before a reply came
//     TIMED_OUT             no reply in 20 seconds
//     CANCELLED             CancelRegistrationRequest or live::Shutdown ended it
[[nodiscard]] Result GetRegistrationRequestResult();

// The HTTP status the service answered the last request with; 0 when it got no reply.
[[nodiscard]] uint32_t GetRegistrationRequestStatus();

// What the service did with a request for a registration (StartRegistrationRequest), from the JSON text of its reply's
// body. A service need not say: UNKNOWN is no failure, and GetRegistrationRequestResult stays the request's result.
enum class RegistrationOutcome : uint8_t {
    UNKNOWN,               // the reply does not say, or says it in a word this SDK does not know; also while a request
                           // runs, before any, and for the other two requests
    KEY_SENT,              // SUCCESS with "result":"key-sent": a new registration, and its key is on its way
    KEY_SENT_AGAIN,        // SUCCESS with "result":"key-resent": the address has a registration; a new key is on its
                           // way, and the key sent before no longer works
    WAITING_FOR_APPROVAL,  // SUCCESS with "result":"requested": recorded, and a key is sent once the service's operator
                           // has approved it
    TOO_SOON,              // THROTTLED with "error":"wait": a key for this address was sent moments ago;
                           // GetRegistrationRetrySeconds has the wait
};

[[nodiscard]] const char *DescribeRegistrationOutcome(RegistrationOutcome outcome);

// The outcome of the last request. The reply's body is read when this or GetRegistrationRetrySeconds is first called
// for a request, so a title that calls neither links no JSON reader.
[[nodiscard]] RegistrationOutcome GetRegistrationRequestOutcome();

// For TOO_SOON, the seconds the service asks the person to wait before the next request ("retry_after"), at most
// MAX_REGISTRATION_RETRY_SECONDS; 0 when the reply names none, a negative one or one that is no number, and for every
// other outcome.
inline constexpr uint32_t MAX_REGISTRATION_RETRY_SECONDS = 3600;
[[nodiscard]] uint32_t GetRegistrationRetrySeconds();

// Ends the request under way without an event: its result is CANCELLED at once, and the next request may start. The
// request's thread is told to stop and closes its connection at its next look, several times a second while it waits
// for the reply; a name look-up or a connection that is being made ends by itself first, in the background. The
// service may have taken a request that was already sent. Nothing when none runs.
void CancelRegistrationRequest();

}  // namespace xodk::live
