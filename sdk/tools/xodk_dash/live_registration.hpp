// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Where a Live service takes its sealed registration requests (<xodk/live/registration.hpp>): a request for a
// registration, a request for a recovery key, and the console's registration with either key. A console the service
// does not know cannot use its accounts service, so ADD and RECOVER go over this interface first. One entry a service,
// found by the domain of its live_service line (live_services.hpp); the host is that line's first DNS server, where
// the service answers.

#pragma once

#include <cstdint>
#include <string_view>

namespace dash::live_registration {

struct Endpoints {
    std::string_view domain;        // the service's, as its profiles hold it; compared without regard to case
    uint16_t port;
    std::string_view requestPath;   // a registration is asked for: the e-mail address
    std::string_view recoveryPath;  // a recovery key is asked for: the gamertag
    std::string_view consolePath;   // the console is registered: its keys, with the registration or the recovery key
    std::string_view publicKey;     // the service's RSA public key the requests are sealed under, PEM
};

// The endpoints of the service with this domain, or null when the dash knows none for it.
[[nodiscard]] const Endpoints *FindEndpoints(std::string_view domain);

}  // namespace dash::live_registration
