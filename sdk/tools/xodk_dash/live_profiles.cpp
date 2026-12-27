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

std::string FormatHeading(const std::vector<live_services::Service> &services, int row)
{
    if (row < 0 || row >= static_cast<int>(services.size()))
        return "PROFILES";
    return UpperCase(services[static_cast<size_t>(row)].label) + " PROFILES";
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

ActionState GetActionState(Action action, const std::vector<live_services::Service> &services, int highlighted, int active, bool profileSelected)
{
    const live_services::Service *service =
        highlighted >= 0 && highlighted < static_cast<int>(services.size()) ? &services[static_cast<size_t>(highlighted)] : nullptr;
    if (service == nullptr)
        return ActionState{false, "NO SERVICE"};
    bool signsUp = !live_services::IsAutomatic(*service) && live_services::IsSameDomain(service->domain, ADD_SERVICE_DOMAIN);
    if (action != Action::DELETE_PROFILE && !signsUp) {
        // Default, the original service, is gone: nothing to say but that the two cannot be pressed.
        if (live_services::IsAutomatic(*service))
            return ActionState{false, ""};
        return ActionState{false, "USE " + UpperCase(service->label) + " TO " + GetActionLabel(action)};
    }
    if (active < 0)
        return ActionState{false, "NO ACTIVE SERVICE"};
    if (highlighted != active)
        return ActionState{false, "ENABLE " + UpperCase(service->label) + " TO " + GetActionLabel(action)};
    if (action == Action::DELETE_PROFILE && !profileSelected)
        return ActionState{false, "SELECT A PROFILE"};
    return ActionState{true, ""};
}

std::string FormatEnableQuestion(std::string_view serviceName)
{
    return "ENABLE XBOX LIVE SERVICE " + UpperCase(serviceName) + "?";
}

// --- The selection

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

std::string DescribeProfile(const Profile &profile, const std::vector<live_services::Service> &services)
{
    std::string lines = "USER ID  " + FormatUserId(profile.id);
    if (!profile.verified)
        return lines + "\nRECORD  NOT VALID";
    lines += "\nDOMAIN  " + UpperCase(profile.domain);
    int service = live_services::FindDomainService(services, profile.domain);
    if (service >= 0)
        lines += "\nSERVICE  " + UpperCase(services[static_cast<size_t>(service)].label);
    lines += "\nREALM  " + UpperCase(profile.realm);
    lines += std::string("\nPASS CODE  ") + (profile.requiresPasscode ? "SET" : "NONE");
    lines += "\nACCOUNT SLOT  " + std::to_string(profile.slot + 1) + " OF " + std::to_string(SLOT_COUNT);
    lines += "\nLAST SIGN-IN  " + FormatSignInTime(profile.lastSignInTime);
    lines += "\nRECORD  VALID";
    return lines;
}

std::string FormatDeleteQuestion(std::string_view gamertag)
{
    return "DELETE " + UpperCase(gamertag) + "?";
}

}  // namespace dash::live_profiles
