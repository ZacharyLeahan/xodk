// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Xbox Live services of the XBOX LIVE tab (live_services.hpp); no files and no network, so it is tested on the PC
// (tests/xodk_dash_host).

#include "live_services.hpp"

#include <charconv>

namespace dash::live_services {

namespace {

// The services listed when xodk_dash.ini has no live_service line (a file from before them): the three its default
// file lists, a line each with the label and the service's two DNS servers.
struct BuiltInService {
    const char *label;
    const char *primaryDns;
    const char *secondaryDns;
    const char *domain;
};
constexpr BuiltInService BUILT_IN_SERVICES[] = {
    {"XB LIVE", "152.42.145.249", "1.1.1.1", "xb.live"},
    {"Insignia", "46.101.64.175", "1.1.1.1", "insignia.live"},
    {"XODK Live", "3.150.193.238", "1.1.1.1", "team-assembly.com"},
};
constexpr const char *DEFAULT_LABEL = "Default";
constexpr std::string_view NO_ADDRESS = "0.0.0.0";

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    return text;
}

// An IPv4 address as four numbers without leading zeros ("192.0.2.10" from "192.000.002.010"), or empty when text is
// not one.
std::string NormaliseAddress(std::string_view text)
{
    std::string address;
    const char *position = text.data();
    const char *end = text.data() + text.size();
    for (int part = 0; part < 4; part++) {
        if (part > 0) {
            if (position == end || *position != '.')
                return "";
            position++;
        }
        unsigned number = 256;
        std::from_chars_result parsed = std::from_chars(position, end, number);
        if (parsed.ec != std::errc() || number > 255)
            return "";
        position = parsed.ptr;
        address += (part > 0 ? "." : "") + std::to_string(number);
    }
    return position == end ? address : "";
}

char LowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

// Whether text can be a service's domain: a host name with a letter in it, short enough for an account record.
bool IsDomain(std::string_view text)
{
    bool hasLetter = false;
    for (char character : text) {
        bool letter = LowerCase(character) >= 'a' && LowerCase(character) <= 'z';
        if (!letter && !(character >= '0' && character <= '9') && character != '.' && character != '-')
            return false;
        hasLetter = hasLetter || letter;
    }
    return hasLetter && text.size() <= MOST_DOMAIN_CHARACTERS;
}

}  // namespace

bool IsAutomatic(const Service &service)
{
    return service.primaryDns.empty();
}

std::vector<Service> ListServices(const std::vector<Service> &fromSettings, bool listed)
{
    std::vector<Service> services{Service{DEFAULT_LABEL, "", "", ""}};
    if (listed) {
        services.insert(services.end(), fromSettings.begin(), fromSettings.end());
        return services;
    }
    for (const BuiltInService &service : BUILT_IN_SERVICES)
        services.push_back(Service{service.label, service.primaryDns, service.secondaryDns, service.domain});
    return services;
}

std::string ParseService(std::string_view value, Service *service)
{
    value = Trim(value);
    std::string_view label;
    std::string_view servers;
    if (!value.empty() && value.front() == '"') {
        size_t closing = value.find('"', 1);
        if (closing == std::string_view::npos)
            return "its name's closing quote is missing";
        label = value.substr(1, closing - 1);
        servers = Trim(value.substr(closing + 1));
        if (servers.empty() || servers.front() != ',')
            return "it has no DNS server after its name";
        servers.remove_prefix(1);
    } else {
        size_t comma = value.find(',');
        if (comma == std::string_view::npos)
            return "it has no DNS server after its name";
        label = Trim(value.substr(0, comma));
        servers = value.substr(comma + 1);
    }
    if (label.empty())
        return "it has no name";
    size_t comma = servers.find(',');
    std::string_view rest = comma == std::string_view::npos ? std::string_view() : servers.substr(comma + 1);
    size_t domainComma = rest.find(',');
    std::string_view second = Trim(rest.substr(0, domainComma));
    std::string_view domain = domainComma == std::string_view::npos ? std::string_view() : Trim(rest.substr(domainComma + 1));
    std::string primary = NormaliseAddress(Trim(servers.substr(0, comma)));
    std::string secondary = second.empty() ? std::string(NO_ADDRESS) : NormaliseAddress(second);
    if (primary.empty() || primary == NO_ADDRESS)
        return "its first DNS server is not an IPv4 address";
    if (secondary.empty())
        return "its second DNS server is not an IPv4 address";
    if (!domain.empty() && !IsDomain(domain))
        return "its domain is not a host name of at most " + std::to_string(MOST_DOMAIN_CHARACTERS) + " characters";
    *service = Service{std::string(label), primary, secondary, std::string(domain)};
    return "";
}

bool CanChoose(const Service &service, bool fixedAddress)
{
    return !IsAutomatic(service) || !fixedAddress;
}

int FindService(const std::vector<Service> &services, const DnsSetting &setting, bool fixedAddress)
{
    for (size_t index = 0; index < services.size(); index++) {
        const Service &service = services[index];
        bool same = setting.manual ? !IsAutomatic(service) && service.primaryDns == setting.primaryDns && service.secondaryDns == setting.secondaryDns
                                   : IsAutomatic(service) && !fixedAddress;
        if (same)
            return static_cast<int>(index);
    }
    return -1;
}

std::string FindServiceName(const std::vector<Service> &services, std::string_view address)
{
    std::string wanted = NormaliseAddress(address);
    if (wanted.empty())
        return "";
    for (const Service &service : services) {
        if (!IsAutomatic(service) && service.primaryDns == wanted)
            return service.label;
    }
    return "";
}

bool IsSameDomain(std::string_view first, std::string_view second)
{
    if (first.empty() || first.size() != second.size())
        return false;
    for (size_t index = 0; index < first.size(); index++) {
        if (LowerCase(first[index]) != LowerCase(second[index]))
            return false;
    }
    return true;
}

int FindDomainService(const std::vector<Service> &services, std::string_view domain)
{
    for (size_t index = 0; index < services.size(); index++) {
        if (IsSameDomain(services[index].domain, domain))
            return static_cast<int>(index);
    }
    return -1;
}

DnsSetting PickService(const std::vector<Service> &services, const DnsSetting &setting, bool fixedAddress, int row, bool on)
{
    if (row < 0 || row >= static_cast<int>(services.size()))
        return setting;
    const Service &service = services[static_cast<size_t>(row)];
    // OFF means something only on the row that is on, and Default cannot be turned off: one row is always the choice.
    if (!on && (FindService(services, setting, fixedAddress) != row || IsAutomatic(service)))
        return setting;
    // ON on Default, and OFF on a service, go to the network's own servers: only where there are any.
    if (!on || IsAutomatic(service))
        return fixedAddress ? setting : DnsSetting{false, setting.primaryDns, setting.secondaryDns};
    return DnsSetting{true, service.primaryDns, service.secondaryDns};
}

bool IsServiceChange(const DnsSetting &before, const DnsSetting &after)
{
    if (before.manual != after.manual)
        return true;
    return after.manual && (before.primaryDns != after.primaryDns || before.secondaryDns != after.secondaryDns);
}

std::string DescribeReason(const Service &service, bool fixedAddress)
{
    return CanChoose(service, fixedAddress) ? "" : "NEEDS DHCP";
}

std::string DescribeDetails(const Service &service, bool active)
{
    auto orNone = [](std::string_view value) {
        return value.empty() || value == NO_ADDRESS ? std::string("NONE") : std::string(value);
    };
    std::string lines = "NAME  " + service.label;
    if (IsAutomatic(service))
        lines += "\nDNS 1  DEFAULT\nDNS 2  DEFAULT\nDOMAIN  " + std::string(ORIGINAL_DOMAIN);
    else
        lines += "\nDNS 1  " + service.primaryDns + "\nDNS 2  " + orNone(service.secondaryDns) + "\nDOMAIN  " + orNone(service.domain);
    return lines + (active ? "\nACTIVE" : "\nNOT ACTIVE");
}

}  // namespace dash::live_services
