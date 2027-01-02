// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests the title makes of a Live service, one at a time, and what each one's end means in words. Three go to
// the service's registration interface (<xodk/live/registration.hpp>), three to its accounts service
// (<xodk/live/profiles.hpp>), and one asks for the console's own account (<xodk/live/live.hpp>). None signs a user in.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <xodk/live/live.hpp>
#include <xodk/live/registration.hpp>
#include "registration_service.hpp"

namespace account {

enum class Request : uint8_t {
    NONE,
    ASK_REGISTRATION_KEY,   // the service sends a registration key to an e-mail address
    REGISTER_CONSOLE,       // the service is told of the console, with the registration key
    CHECK_CONSOLE_ACCOUNT,  // the console's own account is presented to the service, or a new one is asked for
    CHECK_GAMERTAG,
    CREATE_GAMERTAG,
    ASK_RECOVERY_KEY,       // the service sends a recovery key to the address of the gamertag's account
    REGISTER_FOR_RECOVERY,  // the service is told of the console, with the gamertag and its recovery key
    RECOVER_GAMERTAG,
};

// What the person typed. The keys are kept in memory alone and never logged.
struct Entry {
    std::string email;
    std::string gamertag;
    std::string registrationKey;
    std::string recoveryKey;
};

// How a request ended.
struct Outcome {
    bool succeeded = false;
    std::string title;
    std::string detail;
    std::string code;           // the service's own code, for its support; empty when it gave none
    uint32_t retrySeconds = 0;  // how long the service asks to wait before the next registration key
};

// Starts a request: SUCCESS when it is under way.
[[nodiscard]] xodk::live::Result StartRequest(Request request, const Entry &entry, const RegistrationSettings &settings);

// The state of the request started last: RUNNING, or how it ended.
[[nodiscard]] xodk::live::Result GetRequestResult(Request request);

void CancelRequest(Request request);

// What the person is told while the request runs.
[[nodiscard]] const char *DescribeWait(Request request);

// What the person is told of its end, or of a start that was refused. settings is the service the console is set to, or
// null for a service live_account.ini does not describe, whose codes are shown as numbers.
[[nodiscard]] Outcome DescribeEnd(Request request, xodk::live::Result result, const Entry &entry, const RegistrationSettings *settings);

// Whether the console has keys of its own to register, in words.
[[nodiscard]] const char *DescribeCredentials(xodk::live::ConsoleCredentials credentials);

}  // namespace account
