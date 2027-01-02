// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Xbox Live services the XBOX LIVE tab switches the console between. A sign-in finds its service through the
// console's DNS servers (sdk/docs/live.md, "Which service"), so a service here is a label and the two DNS servers that
// answer for it; the first row, Default, is the network's own DNS servers (DHCP's) and is always there. The others are
// xodk_dash.ini's, listed as its title folders are (live_service1 = "NAME",PRIMARY_DNS,SECONDARY_DNS,DOMAIN,TITLE_ID,
// VERSION,REGIONS, up to live_service16; dash_settings.hpp); a file without any such line gets the built-in ones. The domain, which may be
// left out, is the one the service writes into the profiles it makes: it tells which profiles are a service's. The addresses are kept as
// text ("192.0.2.10"), so the table, the matching of the console's DNS settings to a row and the rule that one row is
// on are tested on the PC (tests/xodk_dash_host).

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/live.hpp>

namespace dash::live_services {

inline constexpr int MOST_SERVICES = 16;  // in xodk_dash.ini; the Default row comes before them
inline constexpr size_t MOST_DOMAIN_CHARACTERS = 19;  // what an account record holds of a domain

struct Service {
    std::string label;         // as the tab shows it, in its own spelling
    std::string primaryDns;    // four numbers; empty for the network's own servers (the Default row)
    std::string secondaryDns;  // four numbers, "0.0.0.0" for a service with one server
    std::string domain;        // the domain of the service's profiles, as written; empty when it is not known
    std::optional<xodk::live::ServiceTitle> title = std::nullopt;  // what the service is told the dash is; none: XODK Dash's own

    bool operator==(const Service &other) const = default;
};

// The console's DNS setting: the network's own servers (DHCP's), or two set by hand.
struct DnsSetting {
    bool manual;
    std::string primaryDns;    // four numbers, used while manual
    std::string secondaryDns;

    bool operator==(const DnsSetting &other) const = default;
};

// Whether service is the Default row: the network's own DNS servers.
[[nodiscard]] bool IsAutomatic(const Service &service);

// The tab's rows: Default, then fromSettings (xodk_dash.ini's) when the file lists services (listed), else the
// built-in ones. A service of the file without a title gets the one of the built-in service with its domain, if that has
// one: a file from before the titles goes on working.
[[nodiscard]] std::vector<Service> ListServices(const std::vector<Service> &fromSettings, bool listed);

// A service from the value of a live_service line: "NAME",PRIMARY_DNS,SECONDARY_DNS,DOMAIN,TITLE_ID,VERSION,REGIONS. The name is the quoted
// text as it is written, or without quotes the text before the first comma; spaces around the commas are ignored; the
// addresses are four numbers each, the first not 0.0.0.0, and the second may be left out (also as an empty field
// before a domain). The domain may be left out; one that is given is a host name: letters, digits, dots and dashes,
// at least one letter, at most MOST_DOMAIN_CHARACTERS. The title may be left out too: its ID is two letters and a number
// (XO-100) or eight hex digits, its version (0 when left out) and its regions (every one) are numbers of 32 bits,
// decimal or with 0x. Empty when value is a service, else why not (any bad field makes the whole line no service);
// *service is written only then.
[[nodiscard]] std::string ParseService(std::string_view value, Service *service);

// Whether service can be chosen on a console whose address is fixed (fixedAddress) or DHCP's: every service can, and
// Default only with DHCP, which is where the network's own DNS servers come from.
[[nodiscard]] bool CanChoose(const Service &service, bool fixedAddress);

// The row whose DNS servers are setting's, or -1 when no row's are: servers set by hand on IP ADDRESS, and the
// network's own on a console with a fixed address, which gets none.
[[nodiscard]] int FindService(const std::vector<Service> &services, const DnsSetting &setting, bool fixedAddress);

// The name of the first service whose first DNS server is address (four numbers, with leading zeros or without:
// "192.000.002.010" as IP ADDRESS shows it), or empty when it is no service's.
[[nodiscard]] std::string FindServiceName(const std::vector<Service> &services, std::string_view address);

// Whether two domains are the same, without regard to the case of their letters. Two empty ones are not.
[[nodiscard]] bool IsSameDomain(std::string_view first, std::string_view second);

// The first service whose domain is domain (IsSameDomain), or -1 when it is no service's.
[[nodiscard]] int FindDomainService(const std::vector<Service> &services, std::string_view domain);

// The DNS setting after a radio button is picked on row: ON takes the row's servers, so every other row is off; OFF on
// the row that is on goes back to Default; OFF on any other row, or on Default, changes nothing, and neither does
// anything that would choose a row that cannot be chosen (CanChoose).
[[nodiscard]] DnsSetting PickService(const std::vector<Service> &services, const DnsSetting &setting, bool fixedAddress, int row, bool on);

// Whether a console whose DNS setting goes from before to after asks other DNS servers for its service: from the
// network's own to servers set by hand or back, or to other servers set by hand. The same servers applied again, and
// the network's own both times, are no change.
[[nodiscard]] bool IsServiceChange(const DnsSetting &before, const DnsSetting &after);

// The domain the original Xbox Live wrote into its profiles: Default's, which a console finds through the network's
// own DNS servers.
inline constexpr std::string_view ORIGINAL_DOMAIN = "xbox.com";

// A row shows the service's name alone; its DNS servers are in its details (DescribeDetails), not on the screen.
// What a row that cannot be chosen says beside its name: "NEEDS DHCP" for Default with a fixed address; empty for
// every row that can.
[[nodiscard]] std::string DescribeReason(const Service &service, bool fixedAddress);

// The line shown under the list when the saved DNS servers are set by hand and no row's; IP ADDRESS has the addresses.
inline constexpr const char *CUSTOM_LINE = "CUSTOM DNS SERVERS";

// The details dialog's lines for a service, one fact a line, separated by "\n", as xodk_dash.ini has it: "NAME  XODK",
// "DNS 1  192.0.2.10", "DNS 2  192.0.2.11" (NONE without a second server), "DOMAIN  example.net" (NONE without one)
// and "ACTIVE" or "NOT ACTIVE". Default's servers are the network's own, whatever they are: "DNS 1  DEFAULT" and "DNS
// 2  DEFAULT", and its domain is ORIGINAL_DOMAIN.
[[nodiscard]] std::string DescribeDetails(const Service &service, bool active);

}  // namespace dash::live_services
