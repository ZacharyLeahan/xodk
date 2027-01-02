// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The XBOX LIVE tab's profile dialog on plain values (live_friends.hpp).

#include "live_friends.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include "profile_creation.hpp"

namespace dash::live_friends {

namespace {

std::string UpperCase(std::string_view text)
{
    std::string upper(text);
    for (char &character : upper)
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    return upper;
}

}  // namespace

// --- Where the dialog stands

Layout PlaceDialog(float screenWidth, float top, float bottom, float titleHeight)
{
    constexpr float SCREEN_MARGIN = 12;
    constexpr float PROFILE_SHARE = 0.4f;
    Layout layout{};
    float width = std::min(MOST_DIALOG_WIDTH, screenWidth - 2 * SCREEN_MARGIN);
    float height = std::min(MOST_DIALOG_HEIGHT, bottom - top);
    layout.frame = Box{std::round((screenWidth - width) / 2), std::round(top + (bottom - top - height) / 2), width, height};
    float inner = width - 2 * PANE_PADDING;
    float paneTop = layout.frame.y + PANE_PADDING + titleHeight;
    float paneHeight = layout.frame.y + height - PANE_PADDING - paneTop;
    float profileWidth = std::round((inner - PANE_GAP) * PROFILE_SHARE);
    layout.profile = Box{layout.frame.x + PANE_PADDING, paneTop, profileWidth, paneHeight};
    layout.friends = Box{layout.profile.x + profileWidth + PANE_GAP, paneTop, inner - PANE_GAP - profileWidth, paneHeight};
    layout.rowTextWidth = GetRowTextWidth(layout.friends, MOST_ROW_ACTIONS);
    return layout;
}

float GetRowTextWidth(const Box &friendsPane, int actionCount)
{
    // A row's text starts this far inside the row and ends this far before its actions.
    constexpr float ROW_TEXT_MARGIN = 8;
    float actions = static_cast<float>(actionCount) * ROW_ACTION_WIDTH + static_cast<float>(actionCount - 1) * ROW_ACTION_GAP;
    return friendsPane.width - 2 * PANE_PADDING - SCROLLBAR_ROOM - 2 * ROW_TEXT_MARGIN - actions;
}

Box GetQuestionArea(bool profileDialogOpen, const Box &screen, const Box &tabPanel)
{
    return profileDialogOpen ? screen : tabPanel;
}

// --- A friend's row

const char *GetRowActionLabel(RowAction action)
{
    switch (action) {
    case RowAction::MESSAGE:
        return "MESSAGE";
    case RowAction::REMOVE:
        return "REMOVE";
    case RowAction::ACCEPT:
        return "ACCEPT";
    case RowAction::DECLINE:
        return "DECLINE";
    case RowAction::CANCEL:
        return "CANCEL";
    }
    return "";
}

bool IsInTitle(const Entry &entry)
{
    return !entry.requestReceived && !entry.requestSent && entry.online && entry.titleId != 0;
}

Row DescribeRow(const Entry &entry)
{
    if (entry.requestReceived)
        return Row{"REQUEST RECEIVED", false, false, 2, {RowAction::ACCEPT, RowAction::DECLINE}};
    if (entry.requestSent)
        return Row{"REQUEST SENT", false, false, 1, {RowAction::CANCEL, RowAction::CANCEL}};
    if (IsInTitle(entry))
        return Row{PLAYING_PATTERN, true, true, 2, {RowAction::MESSAGE, RowAction::REMOVE}};
    return Row{entry.online ? "ONLINE" : "OFFLINE", entry.online, false, 2, {RowAction::MESSAGE, RowAction::REMOVE}};
}

// --- The titles friends are in

void FillPattern(std::string_view pattern, std::string_view name, std::string &text)
{
    constexpr std::string_view PLACE = "%s";
    size_t place = pattern.find(PLACE);
    if (place == std::string_view::npos) {
        text.assign(pattern);
        text.push_back(' ');
        text.append(name);
        return;
    }
    text.assign(pattern.substr(0, place));
    text.append(name);
    text.append(pattern.substr(place + PLACE.size()));
}

std::string_view FormatTitleId(uint32_t titleId, std::span<char, TITLE_ID_DIGITS + 1> text)
{
    std::snprintf(text.data(), text.size(), "%08lX", static_cast<unsigned long>(titleId));
    return std::string_view(text.data(), TITLE_ID_DIGITS);
}

std::string ChooseTitleName(uint32_t titleId, std::string_view scanned, std::string_view saved, uint32_t ownTitleId)
{
    if (!scanned.empty())
        return std::string(scanned);
    if (!saved.empty())
        return std::string(saved);
    if (titleId == ownTitleId)
        return OWN_TITLE_NAME;
    char digits[TITLE_ID_DIGITS + 1];
    return std::string(FormatTitleId(titleId, digits));
}

int FindTitleName(const TitleNames &names, uint32_t titleId)
{
    for (size_t place = 0; place < names.count; place++) {
        if (names.slots[place].titleId == titleId)
            return static_cast<int>(place);
    }
    return -1;
}

int AddTitleName(TitleNames &names, uint32_t titleId, std::string_view name)
{
    if (names.count >= names.slots.size())
        return -1;
    size_t length = std::min(name.size(), TITLE_NAME_BYTES - 1);
    // A cut inside a UTF-8 character goes back to the character's first byte.
    while (length < name.size() && length > 0 && (static_cast<unsigned char>(name[length]) & 0xC0) == 0x80)
        length--;
    TitleNames::Slot &slot = names.slots[names.count];
    slot.titleId = titleId;
    std::copy_n(name.data(), length, slot.name.data());
    slot.name[length] = '\0';
    return static_cast<int>(names.count++);
}

std::string_view GetTitleName(const TitleNames &names, int place)
{
    if (place < 0 || static_cast<size_t>(place) >= names.count)
        return {};
    return names.slots[static_cast<size_t>(place)].name.data();
}

std::string FormatRemoveQuestion(std::string_view gamertag)
{
    return "REMOVE " + UpperCase(gamertag) + "?";
}

// --- The friends pane

Availability GetAvailability(const std::vector<live_services::Service> &services, int highlighted, int active, bool recordValid,
                             bool registered, const live_profiles::Availability &network)
{
    if (!recordValid)
        return Availability{false, "RECORD NOT VALID"};
    if (highlighted < 0 || highlighted >= static_cast<int>(services.size()))
        return Availability{false, "NO SERVICE"};
    const live_services::Service &service = services[static_cast<size_t>(highlighted)];
    if (live_services::IsAutomatic(service))
        return Availability{false, "NO FRIENDS SERVICE ON DEFAULT"};
    if (active < 0)
        return Availability{false, "NO ACTIVE SERVICE"};
    if (highlighted != active)
        return Availability{false, "ENABLE " + UpperCase(service.label) + " TO MANAGE FRIENDS"};
    if (!registered)
        return Availability{false, live_profiles::DescribeNotRegistered(xodk::live::Result::CONSOLE_NOT_REGISTERED, service.label)};
    if (!network.enabled)
        return Availability{false, network.reason};
    return Availability{true, ""};
}

bool HoldsSignIn(Phase phase)
{
    return phase == Phase::LOGGING_IN || phase == Phase::LOADING || phase == Phase::READY;
}

const char *GetPhaseLine(Phase phase)
{
    switch (phase) {
    case Phase::LOGGED_OUT:
        return "NOT LOGGED IN";
    case Phase::ENTERING_PASSCODE:
        return "ENTER PASS CODE";
    case Phase::LOGGING_IN:
        return live_profiles::LOGGING_IN_TEXT;
    case Phase::LOADING:
        return "LOADING FRIENDS...";
    case Phase::UNAVAILABLE:
    case Phase::READY:
    case Phase::FAILED:
        break;
    }
    return "";
}

const char *GetPaneButton(Phase phase)
{
    switch (phase) {
    case Phase::READY:
        return "ADD FRIEND";
    case Phase::FAILED:
        return "TRY AGAIN";
    case Phase::UNAVAILABLE:
    case Phase::LOGGED_OUT:
    case Phase::ENTERING_PASSCODE:
    case Phase::LOGGING_IN:
    case Phase::LOADING:
        break;
    }
    return nullptr;
}

Step GetNextStep(Phase phase, const SessionFacts &facts)
{
    using xodk::live::SignInState;
    if (!HoldsSignIn(phase))
        return Step{phase, Command::NONE};
    if (facts.signIn == SignInState::FAILED || facts.signIn == SignInState::SIGNED_OUT)
        return Step{Phase::FAILED, Command::END_SESSION};
    if (phase == Phase::LOGGING_IN)
        return facts.signIn == SignInState::SIGNED_IN ? Step{Phase::LOADING, Command::WATCH} : Step{phase, Command::NONE};
    // A sign-in that Live starts again by itself shows as signing in: the list stays as it is meanwhile.
    if (facts.signIn != SignInState::SIGNED_IN)
        return Step{phase, Command::NONE};
    if (phase == Phase::LOADING) {
        bool loaded = facts.listChanged || facts.loadingMilliseconds >= LOAD_WAIT_MILLISECONDS;
        return loaded ? Step{Phase::READY, Command::READ_LIST} : Step{phase, Command::NONE};
    }
    return Step{Phase::READY, facts.listChanged ? Command::READ_LIST : Command::NONE};
}

// --- The focus

PaneRows PaneRows::OfConversations(size_t count)
{
    PaneRows rows;
    rows.conversationCount = count;
    return rows;
}

int PaneRows::GetCount() const
{
    return static_cast<int>(friends.size() + conversationCount);
}

int PaneRows::GetActionCount(int row) const
{
    return static_cast<size_t>(row) < friends.size() ? DescribeRow(friends[static_cast<size_t>(row)]).actionCount : 1;
}

Focus ClampFocus(Focus focus, const PaneRows &paneRows, bool hasButton, bool canLogin, bool canStay)
{
    int rows = paneRows.GetCount();
    focus.row = std::clamp(focus.row, 0, std::max(0, rows - 1));
    if (focus.area == Area::ROW && rows == 0)
        focus.area = Area::BUTTON;
    if (focus.area == Area::BUTTON && !hasButton)
        focus.area = rows > 0 ? Area::ROW : Area::LOGIN;
    if (focus.area == Area::STAY && !canStay)
        focus.area = Area::LOGIN;
    if (focus.area == Area::LOGIN && !canLogin)
        focus.area = Area::PROFILE;
    focus.action = std::clamp(focus.action, 0, paneRows.GetActionCount(focus.row) - 1);
    return focus;
}

void MoveFocus(Focus &focus, live_profiles::Direction direction, const PaneRows &paneRows, bool hasButton, bool canLogin, bool canStay)
{
    using live_profiles::Direction;
    int rows = paneRows.GetCount();
    focus = ClampFocus(focus, paneRows, hasButton, canLogin, canStay);
    switch (focus.area) {
    case Area::STAY:
        if (direction == Direction::DOWN)
            focus.area = Area::LOGIN;
        else if (direction == Direction::RIGHT && rows > 0)
            focus.area = Area::ROW;
        else if (direction == Direction::RIGHT && hasButton)
            focus.area = Area::BUTTON;
        break;
    case Area::LOGIN:
        if (direction == Direction::RIGHT)
            focus.area = Area::PROFILE;
        else if (direction == Direction::UP && canStay)
            focus.area = Area::STAY;
        break;
    case Area::PROFILE:
        if (direction == Direction::LEFT)
            focus.area = Area::LOGIN;
        else if (direction == Direction::UP && canStay)
            focus.area = Area::STAY;
        else if (direction == Direction::RIGHT && rows > 0)
            focus.area = Area::ROW;
        else if (direction == Direction::RIGHT && hasButton)
            focus.area = Area::BUTTON;
        break;
    case Area::ROW:
        if (direction == Direction::UP) {
            focus.row = std::max(0, focus.row - 1);
        } else if (direction == Direction::DOWN) {
            if (focus.row < rows - 1)
                focus.row++;
            else if (hasButton)
                focus.area = Area::BUTTON;
        } else if (direction == Direction::RIGHT) {
            focus.action++;
        } else if (focus.action > 0) {
            focus.action--;
        } else {
            focus.area = Area::PROFILE;
        }
        break;
    case Area::BUTTON:
        if (direction == Direction::UP && rows > 0)
            focus.area = Area::ROW;
        else if (direction == Direction::LEFT)
            focus.area = Area::PROFILE;
        break;
    }
    focus = ClampFocus(focus, paneRows, hasButton, canLogin, canStay);
}

Focus KeepFocus(Focus focus, uint64_t focusedUser, std::span<const Entry> friends, bool hasButton, bool canLogin, bool canStay)
{
    for (size_t row = 0; focusedUser != 0 && row < friends.size(); row++) {
        if (friends[row].id == focusedUser) {
            focus.row = static_cast<int>(row);
            break;
        }
    }
    return ClampFocus(focus, friends, hasButton, canLogin, canStay);
}

bool CanStay(bool stays, bool canLogin, bool hasPasscode)
{
    return stays || (canLogin && !hasPasscode);
}

// --- What arrives for the gamertag

std::vector<Arrival> TakeNewArrivals(std::vector<Arrival> &seen, const std::vector<Arrival> &waiting)
{
    std::vector<Arrival> arrived;
    for (const Arrival &arrival : waiting) {
        bool known = std::ranges::any_of(seen, [&arrival](const Arrival &other) {
            return other.user == arrival.user && other.isInvite == arrival.isInvite && other.inviteTime == arrival.inviteTime;
        });
        if (!known)
            arrived.push_back(arrival);
    }
    seen = waiting;
    return arrived;
}

std::vector<std::string> FormatArrivals(const std::vector<Arrival> &arrivals, const std::vector<std::string> &titleNames)
{
    std::vector<std::string> toasts;
    for (bool invites : {false, true}) {
        size_t count = 0;
        size_t last = 0;
        for (size_t index = 0; index < arrivals.size(); index++) {
            if (arrivals[index].isInvite == invites) {
                count++;
                last = index;
            }
        }
        if (count > 1)
            toasts.push_back(std::to_string(count) + (invites ? " GAME INVITES" : " FRIEND REQUESTS"));
        else if (count == 1 && invites)
            toasts.push_back(UpperCase(arrivals[last].gamertag) + " INVITES YOU TO PLAY " + UpperCase(titleNames[last]));
        else if (count == 1)
            toasts.push_back("FRIEND REQUEST FROM " + UpperCase(arrivals[last].gamertag));
    }
    return toasts;
}

// --- Changes and failures

Change GetChange(RowAction action)
{
    switch (action) {
    case RowAction::MESSAGE:
        break;
    case RowAction::REMOVE:
        return Change::REMOVE;
    case RowAction::ACCEPT:
        return Change::ACCEPT;
    case RowAction::DECLINE:
        return Change::DECLINE;
    case RowAction::CANCEL:
        return Change::CANCEL;
    }
    return Change::NONE;
}

const char *GetStatusLine(bool requesting, Change running)
{
    if (requesting)
        return "SENDING REQUEST...";
    return running != Change::NONE ? "UPDATING..." : "";
}

const char *GetFailureTitle(Change change)
{
    switch (change) {
    case Change::REMOVE:
        return "NOT REMOVED";
    case Change::ACCEPT:
        return "NOT ACCEPTED";
    case Change::DECLINE:
        return "NOT DECLINED";
    case Change::CANCEL:
        return "NOT CANCELLED";
    case Change::REQUEST:
        return "REQUEST NOT SENT";
    case Change::NONE:
        break;
    }
    return "FRIENDS LIST NOT CHANGED";
}

std::string DescribeFailure(Change change, xodk::live::Result result, uint32_t serviceCode, std::string_view description)
{
    using profile_creation::Outcome;
    using xodk::live::Result;
    switch (result) {
    case Result::NOT_IN_LIST:
        // A request by gamertag: the service knows no such user. Any other change: the entry has left the list.
        return change == Change::REQUEST ? "UNKNOWN GAMERTAG" : "NO LONGER IN FRIENDS LIST";
    case Result::ALREADY_IN_LIST:
        return "ALREADY IN FRIENDS LIST";
    case Result::TABLE_FULL:
        return "FRIENDS LIST FULL";
    case Result::INVALID_ARGUMENT:
        // The page's check has passed the name: what Live still refuses is the profile's own.
        if (change == Change::REQUEST)
            return "OWN GAMERTAG";
        // An answer to a request is refused for the one the profile sent itself, which only the other user answers.
        if (change == Change::ACCEPT || change == Change::DECLINE)
            return "REQUEST WAS SENT BY THIS PROFILE";
        if (change != Change::NONE)
            return "NOT POSSIBLE FOR THIS ENTRY";
        break;
    case Result::BUSY:
        return "BUSY, TRY AGAIN";
    case Result::WRONG_PASSCODE:
        return WRONG_PASSCODE;
    case Result::NO_ACCOUNT:
        return "PROFILE NOT ON THIS CONSOLE";
    case Result::USER_REFUSED:
        return "PROFILE REFUSED BY THE SERVICE";
    case Result::SIGNED_IN_ELSEWHERE:
        return "LOGGED IN ON ANOTHER CONSOLE";
    case Result::NOT_SIGNED_IN:
        return "NOT LOGGED IN";
    case Result::SERVICE_FAILED: {
        char text[48];
        std::snprintf(text, sizeof(text), "SERVICE REFUSED (0x%08lX)", static_cast<unsigned long>(serviceCode));
        return text;
    }
    default:
        break;
    }
    // What a sign-in shares with ADD's and RECOVER's requests reads as it does there.
    Outcome outcome = profile_creation::FindOutcome(profile_creation::Request::CREATION, result);
    switch (outcome) {
    case Outcome::CONSOLE_NOT_REGISTERED:
    case Outcome::CLOCK_SKEW:
    case Outcome::NO_NETWORK:
    case Outcome::SERVICE_UNREACHABLE:
    case Outcome::TIMED_OUT:
    case Outcome::THROTTLED:
    case Outcome::INVALID_REPLY:
        return profile_creation::DescribeOutcome(profile_creation::Request::CREATION, outcome, serviceCode, {});
    default:
        break;
    }
    return "FAILED: " + UpperCase(description);
}

std::string FormatSignInDetails(const SignInFacts &facts)
{
    char text[224];
    std::snprintf(text, sizeof(text),
                  "detail code 0x%08lX, ticket server error %ld, %lu ticket and %lu gateway datagrams sent, %lu errors not acted on (last %ld), "
                  "%lu replies not understood (first byte 0x%02X)",
                  static_cast<unsigned long>(facts.detailCode), static_cast<long>(facts.ticketServerError),
                  static_cast<unsigned long>(facts.ticketRequests), static_cast<unsigned long>(facts.gatewayRequests),
                  static_cast<unsigned long>(facts.unheededErrors), static_cast<long>(facts.unheededErrorCode),
                  static_cast<unsigned long>(facts.unreadReplies), static_cast<unsigned>(facts.unreadReplyType));
    return text;
}

std::string DescribeUnreadReplies(xodk::live::Result result, uint32_t unreadReplies)
{
    if (result != xodk::live::Result::SERVICE_UNREACHABLE || unreadReplies == 0)
        return "";
    return "SERVICE REPLY NOT UNDERSTOOD";
}

std::string DescribeOtherService(xodk::live::Result result, std::string_view machineDomain, std::string_view profileDomain)
{
    using xodk::live::Result;
    if (result != Result::CONSOLE_NOT_REGISTERED && result != Result::NO_CONSOLE_CREDENTIALS)
        return "";
    if (machineDomain.empty() || profileDomain.empty() || live_services::IsSameDomain(machineDomain, profileDomain))
        return "";
    return "CONSOLE SET UP FOR " + UpperCase(machineDomain);
}

}  // namespace dash::live_friends
