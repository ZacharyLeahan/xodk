// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The service whose registration interface the title uses (<xodk/live/registration.hpp>), read from live_account.ini
// beside the XBE: where its sealed requests go, the public key they are sealed under, the form of its keys and what its
// accounts service's codes mean. Live finds the service a console is set to by itself, but its registration interface has
// no name to look up: a dashboard has to know it for each service.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/registration.hpp>

namespace account {

struct ServiceCode {
    uint32_t code;
    std::string meaning;
};

struct RegistrationSettings {
    std::string name;
    std::string server;               // the service's DNS server, which takes the requests too
    uint16_t port = 80;
    std::string registrationKeyPath;  // asks for a registration key
    std::string recoveryKeyPath;      // asks for a recovery key
    std::string consolePath;          // registers the console
    std::string publicKey;            // PEM
    std::string keyPattern;           // a ui::KeyboardState pattern
    std::vector<ServiceCode> codes;
};

// Reads live_account.ini and the key file it names; false when either cannot be read.
[[nodiscard]] bool LoadRegistrationSettings(RegistrationSettings *settings);

// Whether the console is set to this service: its first DNS server is the service's. The network must be running.
[[nodiscard]] bool IsConsoleSetToService(const RegistrationSettings &settings);

// Where a request to one of the three paths goes. It points into settings.
[[nodiscard]] xodk::live::RegistrationService MakeRegistrationService(const RegistrationSettings &settings, std::string_view path);

}  // namespace account
