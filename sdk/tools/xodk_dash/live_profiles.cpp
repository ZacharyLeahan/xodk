// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The XBOX LIVE tab's profiles panel on plain values (live_profiles.hpp).

#include "live_profiles.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

namespace dash::live_profiles {

namespace {

constexpr int SLOT_COUNT = 8;  // the hard disk's account slots

std::string UpperCase(std::string_view text)
{
    std::string upper(text);
    for (char &character : upper)
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    return upper;
}

}  // namespace

// --- The two panes

Split SplitPanel(float x, float width, float inset, float gap)
{
    float each = (width - 2 * inset - gap) / 2;
    return Split{x + inset, each, x + inset + each + gap, each};
}

// --- Whether the tab can be used

Availability GetAvailability(const NetworkFacts &network)
{
    if (network.stopped)
        return Availability{false, "NO NETWORK"};
    if (!network.running)
        return Availability{false, network.manualAddress ? "APPLYING STATIC ADDRESS" : "WAITING FOR DHCP"};
    if (network.cableOut)
        return Availability{false, "NO CABLE"};
    return Availability{true, ""};
}

// --- A service's profiles

std::vector<int> ListServiceProfiles(const std::vector<Profile> &profiles, const std::vector<live_services::Service> &services, int row)
{
    std::vector<int> listed;
    if (row < 0 || row >= static_cast<int>(services.size()))
        return listed;
    const live_services::Service &service = services[static_cast<size_t>(row)];
    for (size_t index = 0; index < profiles.size(); index++) {
        const std::string &domain = profiles[index].domain;
        bool original = live_services::IsSameDomain(live_services::ORIGINAL_DOMAIN, domain);
        bool own = live_services::IsAutomatic(service) ? original
                   : service.domain.empty()            ? !original && live_services::FindDomainService(services, domain) < 0
                                                       : live_services::IsSameDomain(service.domain, domain);
        if (own)
            listed.push_back(static_cast<int>(index));
    }
    return listed;
}

bool ShowsDomains(const std::vector<live_services::Service> &services, int row)
{
    if (row < 0 || row >= static_cast<int>(services.size()))
        return false;
    const live_services::Service &service = services[static_cast<size_t>(row)];
    return !live_services::IsAutomatic(service) && service.domain.empty();
}

// --- The actions

const char *GetActionLabel(Action action)
{
    switch (action) {
    case Action::ADD:
        return "ADD";
    case Action::RECOVER:
        return "RECOVER";
    case Action::DELETE_PROFILE:
        return "DELETE";
    }
    return "";
}

ActionState GetActionState(Action action, const std::vector<live_services::Service> &services, int highlighted, int active,
                           const AccountState &account)
{
    const live_services::Service *service =
        highlighted >= 0 && highlighted < static_cast<int>(services.size()) ? &services[static_cast<size_t>(highlighted)] : nullptr;
    if (service == nullptr)
        return ActionState{false, "NO SERVICE"};
    bool signsUp = !live_services::IsAutomatic(*service) && live_services::IsSameDomain(service->domain, ADD_SERVICE_DOMAIN);
    // ADD is XODK's own service's. RECOVER is every service's that has a domain in the table: the profiles it brings
    // back are known by it. For any other service the button with the focus says that it is not supported.
    bool recovers = !live_services::IsAutomatic(*service) && !service->domain.empty();
    bool supported = action == Action::DELETE_PROFILE || (action == Action::ADD ? signsUp : recovers);
    if (!supported)
        return ActionState{false, NOT_SUPPORTED, true};
    if (active < 0)
        return ActionState{false, "NO ACTIVE SERVICE"};
    if (highlighted != active)
        return ActionState{false, "ENABLE " + UpperCase(service->label) + " TO " + GetActionLabel(action)};
    // A service that registers no console by itself recovers a profile for a console it knows alone.
    if (action == Action::RECOVER && !signsUp && !account.matches)
        return ActionState{false, "CONSOLE NOT REGISTERED WITH " + UpperCase(service->label), false, true};
    return ActionState{true, ""};
}

std::string FormatEnableQuestion(std::string_view serviceName)
{
    return "ENABLE XBOX LIVE SERVICE " + UpperCase(serviceName) + "?";
}

// --- The selection

std::string FormatAddress(const Profile &profile)
{
    return profile.gamertag + "@" + profile.domain;
}

bool StaysLoggedIn(const std::vector<std::string> &addresses, const Profile &profile)
{
    const std::string wanted = UpperCase(FormatAddress(profile));
    return std::ranges::any_of(addresses, [&wanted](const std::string &address) {
        return UpperCase(address) == wanted;
    });
}

std::vector<std::string> ChangeStay(const std::vector<std::string> &addresses, const Profile &profile, bool stays)
{
    std::vector<std::string> changed;
    for (const std::string &address : addresses) {
        const size_t separator = address.rfind('@');
        const std::string domain = separator == std::string::npos ? std::string() : address.substr(separator + 1);
        if (UpperCase(domain) != UpperCase(profile.domain))
            changed.push_back(address);
    }
    if (stays)
        changed.push_back(FormatAddress(profile));
    return changed;
}

std::vector<std::string> DropDeletedStays(const std::vector<std::string> &addresses, const std::vector<Profile> &profiles)
{
    std::vector<std::string> kept;
    for (const std::string &address : addresses) {
        bool stored = std::ranges::any_of(profiles, [&address](const Profile &profile) {
            return StaysLoggedIn({address}, profile);
        });
        if (stored)
            kept.push_back(address);
    }
    return kept;
}

int FindLoginAtStart(const std::vector<Profile> &profiles, const std::vector<live_services::Service> &services, int active,
                     const std::vector<std::string> &addresses)
{
    for (int place : ListServiceProfiles(profiles, services, active)) {
        const Profile &profile = profiles[static_cast<size_t>(place)];
        if (!profile.requiresPasscode && StaysLoggedIn(addresses, profile))
            return place;
    }
    return -1;
}

std::string FormatLoggedIn(std::string_view gamertag)
{
    return UpperCase(gamertag) + " LOGGED IN";
}

std::string FormatLoggedOut(std::string_view gamertag)
{
    return UpperCase(gamertag) + " LOGGED OUT";
}

std::string FormatLoginFailed(std::string_view gamertag)
{
    return UpperCase(gamertag) + " LOGIN FAILED";
}

std::string FormatLoginLine(std::string_view gamertag, std::string_view serviceName)
{
    return "(" + std::string(gamertag) + "@" + std::string(serviceName) + ")";
}

std::string FormatLoginQuestion(std::string_view serviceName, std::string_view gamertag)
{
    return "LOG IN TO " + UpperCase(serviceName) + " USING " + UpperCase(gamertag) + "?";
}

std::string FormatLoginDetail(std::string_view loggedIn)
{
    return "LOGS OUT " + UpperCase(loggedIn) + ".";
}

Selection ClampSelection(Selection selection, int profileCount)
{
    selection.profile = std::clamp(selection.profile, 0, std::max(0, profileCount - 1));
    selection.action = std::clamp(selection.action, 0, ACTION_COUNT - 1);
    if (profileCount <= 0)
        selection.onActions = true;
    return selection;
}

Selection EnterSelection(int profileCount)
{
    return ClampSelection(Selection{}, profileCount);
}

bool MoveSelection(Selection &selection, Direction direction, int profileCount)
{
    selection = ClampSelection(selection, profileCount);
    if (!selection.onActions) {
        if (direction == Direction::UP)
            selection.profile = std::max(0, selection.profile - 1);
        else if (direction == Direction::DOWN && selection.profile == profileCount - 1)
            selection.onActions = true;
        else if (direction == Direction::DOWN)
            selection.profile++;
        return direction == Direction::LEFT;
    }
    if (direction == Direction::UP) {
        selection.onActions = profileCount <= 0;
    } else if (direction == Direction::RIGHT) {
        selection.action = std::min(ACTION_COUNT - 1, selection.action + 1);
    } else if (direction == Direction::LEFT) {
        if (selection.action == 0)
            return true;
        selection.action--;
    }
    return false;
}

// --- What the panel says

std::string FormatProfileRow(std::string_view gamertag, std::string_view domain, float width, float (*measure)(std::string_view text))
{
    std::string row(gamertag);
    if (domain.empty())
        return row;
    std::string whole = row + " (" + std::string(domain) + ")";
    if (measure(whole) <= width)
        return whole;
    // The longest start of the domain that fits with ".." after it; none of it may be left.
    for (size_t kept = domain.size(); kept-- > 0;) {
        std::string shortened = row + " (" + std::string(domain.substr(0, kept)) + "..)";
        if (measure(shortened) <= width)
            return shortened;
    }
    return row;
}

const char *DescribePasscode(bool requiresPasscode)
{
    return requiresPasscode ? "PASS CODE SET" : "NO PASS CODE";
}

std::string FormatUserId(uint64_t id)
{
    char text[20];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    return text;
}

std::string FormatSignInTime(uint64_t time)
{
    // A FILETIME counts 100 ns from 1601-01-01; the calendar's days count from 1970-01-01, 134 774 days later.
    constexpr uint64_t TICKS_PER_MINUTE = 600'000'000;
    constexpr int64_t MINUTES_PER_DAY = 1440;
    constexpr int64_t DAYS_TO_1970 = 134'774;
    if (time == 0)
        return "NEVER";
    int64_t minutes = static_cast<int64_t>(time / TICKS_PER_MINUTE);
    std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{minutes / MINUTES_PER_DAY - DAYS_TO_1970}}};
    int minuteOfDay = static_cast<int>(minutes % MINUTES_PER_DAY);
    char text[40];
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u %02d:%02d UTC", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), minuteOfDay / 60, minuteOfDay % 60);
    return text;
}

std::vector<Fact> ListProfileFacts(const Profile &profile, const std::vector<live_services::Service> &services)
{
    std::vector<Fact> facts;
    facts.push_back(Fact{"GAMERTAG", profile.gamertag});
    facts.push_back(Fact{"USER ID", FormatUserId(profile.id)});
    if (!profile.verified) {
        facts.push_back(Fact{"RECORD", "NOT VALID"});
        return facts;
    }
    facts.push_back(Fact{"DOMAIN", UpperCase(profile.domain)});
    int service = live_services::FindDomainService(services, profile.domain);
    if (service >= 0)
        facts.push_back(Fact{"SERVICE", UpperCase(services[static_cast<size_t>(service)].label)});
    facts.push_back(Fact{"REALM", UpperCase(profile.realm)});
    facts.push_back(Fact{"PASS CODE", profile.requiresPasscode ? "SET" : "NONE"});
    facts.push_back(Fact{"ACCOUNT SLOT", std::to_string(profile.slot + 1) + " OF " + std::to_string(SLOT_COUNT)});
    facts.push_back(Fact{"LAST LOGIN", FormatSignInTime(profile.lastSignInTime)});
    facts.push_back(Fact{"RECORD", "VALID"});
    return facts;
}

bool OffersRegistration(const live_services::Service &service)
{
    return !live_services::IsAutomatic(service) && !service.domain.empty();
}

bool IsRegistered(const live_services::Service &service, const std::vector<std::string> &registeredDomains)
{
    return OffersRegistration(service) && std::ranges::any_of(registeredDomains, [&service](const std::string &domain) {
               return live_services::IsSameDomain(domain, service.domain);
           });
}

bool CanPressRegistration(const std::vector<live_services::Service> &services, int row, int active)
{
    return row >= 0 && row == active && row < static_cast<int>(services.size()) && OffersRegistration(services[static_cast<size_t>(row)]);
}

std::string FormatRegisterQuestion(std::string_view serviceName)
{
    return "REGISTER THIS CONSOLE WITH " + UpperCase(serviceName) + "?";
}

std::string FormatUnregisterQuestion(std::string_view serviceName)
{
    return "UNREGISTER FROM " + UpperCase(serviceName) + "?";
}

std::string FormatUnregisterAlert(size_t gamertags)
{
    return gamertags == 0 ? std::string() : "ALL GAMERTAGS FOR THIS SERVICE WILL ALSO BE DELETED (" + std::to_string(gamertags) + ").";
}

std::string DescribeUnregistered(std::string_view serviceName, size_t gamertags)
{
    std::string text = "console unregistered from " + std::string(serviceName);
    if (gamertags > 0)
        text += ", " + std::to_string(gamertags) + (gamertags == 1 ? " gamertag deleted" : " gamertags deleted");
    return text;
}

std::string FormatDeleteQuestion(std::string_view gamertag)
{
    return "DELETE " + UpperCase(gamertag) + "?";
}

// --- The console's account

ConsoleAccountLine FormatConsoleAccount(xodk::live::Result read, std::string_view name, std::string_view domain)
{
    ConsoleAccountLine line;
    if (read == xodk::live::Result::SUCCESS) {
        line.domain = domain;
        line.text = UpperCase(name);
        if (!domain.empty())
            line.text += "@" + UpperCase(domain);
        line.isAccount = true;
        return line;
    }
    line.text = read == xodk::live::Result::NO_ACCOUNT ? NO_CONSOLE_ACCOUNT : CONSOLE_ACCOUNT_NOT_READABLE;
    return line;
}

std::string GetAccountDomain(const live_services::Service &service)
{
    return live_services::IsAutomatic(service) ? std::string() : service.domain;
}

ConfigStatus JudgeConfig(bool hasActiveService, std::string_view accountDomain, std::string_view activeDomain)
{
    if (!hasActiveService || accountDomain.empty())
        return ConfigStatus::UNKNOWN;
    if (activeDomain.empty())
        return ConfigStatus::NOT_VALIDATED;
    return live_services::IsSameDomain(accountDomain, activeDomain) ? ConfigStatus::OK : ConfigStatus::MISMATCH;
}

bool NeedsAccountSetup(bool storeRead, std::string_view accountDomain, std::string_view activeDomain)
{
    return storeRead && !activeDomain.empty() && !live_services::IsSameDomain(accountDomain, activeDomain);
}

bool IsStoreRead(const ConsoleAccountLine &line)
{
    return line.isAccount || line.text == NO_CONSOLE_ACCOUNT;
}

Availability GetTabAvailability(const Availability &network, const char *busyText)
{
    if (!network.enabled)
        return network;
    if (busyText != nullptr && busyText[0] != '\0')
        return Availability{false, busyText};
    return network;
}

bool CancelsAccountSetup(Activity activity)
{
    return activity != Activity::CHANGE_TAB;
}

std::string DescribeAccountSetup(xodk::live::Result result, std::string_view serviceName, std::string_view description)
{
    using xodk::live::Result;
    std::string service(serviceName);
    switch (result) {
    case Result::SUCCESS:
        return "console account set for " + service;
    case Result::CONSOLE_NOT_REGISTERED:
    case Result::NO_CONSOLE_CREDENTIALS:
        return service + " gave this console no account";
    case Result::SERVICE_UNREACHABLE:
    case Result::NO_NETWORK:
    case Result::CONNECTION_LOST:
        return service + " not reachable";
    case Result::CANCELLED:
        return "console account setup for " + service + " cancelled";
    case Result::TIMED_OUT:
        return "console account setup for " + service + " not finished in time";
    default:
        break;
    }
    return "console account not set for " + service + ": " + std::string(description);
}

std::string DescribeNotRegistered(xodk::live::Result result, std::string_view serviceName)
{
    if (result != xodk::live::Result::CONSOLE_NOT_REGISTERED || serviceName.empty())
        return "";
    return "CONSOLE NOT REGISTERED WITH " + UpperCase(serviceName);
}

const char *GetConfigLine(ConfigStatus status)
{
    switch (status) {
    case ConfigStatus::OK:
        return CONFIG_OK;
    case ConfigStatus::MISMATCH:
        return CONFIG_MISMATCH;
    case ConfigStatus::NOT_VALIDATED:
        return CONFIG_NOT_VALIDATED;
    case ConfigStatus::UNKNOWN:
        break;
    }
    return nullptr;
}

std::string DescribeAccountSwitch(xodk::live::Result used, std::string_view domain, std::string_view description)
{
    std::string service(domain);
    if (used == xodk::live::Result::SUCCESS)
        return "console account set for " + service;
    if (used == xodk::live::Result::NO_ACCOUNT)
        return "no console account kept for " + service;
    return "console account not set for " + service + ": " + std::string(description);
}

float GetConsoleAccountHeight(float headingHeight, float textHeight)
{
    return 6 + headingHeight + 4 + textHeight + 2;
}

float GetServiceListHeight(int rows, float rowHeight, float available, float linesHeight, float accountHeight)
{
    float room = std::max(rowHeight, available - linesHeight - accountHeight);
    return std::min(static_cast<float>(rows) * rowHeight, room);
}

}  // namespace dash::live_profiles
