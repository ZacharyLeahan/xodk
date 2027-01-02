// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Live services' sealed registration endpoints (live_registration.hpp).

#include "live_registration.hpp"

#include "live_services.hpp"

namespace dash::live_registration {

namespace {

// XODK Live's registration public key (RSA, 2048 bits): what a request to it is sealed under.
constexpr std::string_view XODK_LIVE_PUBLIC_KEY =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuVXMHoOEa2z6v34Cm0B/\n"
    "unjdZfNyjTy9Z7Ncx7UPkXinTIsDroqKYuhO9GsXpafjNK4hVS+i5ZZCwETLOZSl\n"
    "YyeVrH+H/3yr2ZBFJtJOXFosrYqBvTr+hWJaHEsKONavXceOIyis7yI4O4MaOWrX\n"
    "pM9Rh/IiudvcR6YrTJ6f0MYfFv/H8jHrn4o9+tlh8/YFmo3XhH16MCTowUmxWWaP\n"
    "M2JDEy8pe/FEEa+ntCYu4plDTt3cBLSyOvsgSHLRciLQNV08j3PI7ZPhq3w6Q0WR\n"
    "OE4sYxWmDL+vbVgF4atgbj32tq+4Ikj5wLCjZye/YJCMM3540+9IFu3at358RFLD\n"
    "twIDAQAB\n"
    "-----END PUBLIC KEY-----\n";

constexpr Endpoints SERVICES[] = {
    {"team-assembly.com", 80, "/api/v1/registrations/request/sealed", "/api/v1/recovery/request/sealed", "/api/v1/xbox/sealed", XODK_LIVE_PUBLIC_KEY},
};

}  // namespace

const Endpoints *FindEndpoints(std::string_view domain)
{
    for (const Endpoints &service : SERVICES) {
        if (live_services::IsSameDomain(service.domain, domain))
            return &service;
    }
    return nullptr;
}

}  // namespace dash::live_registration
