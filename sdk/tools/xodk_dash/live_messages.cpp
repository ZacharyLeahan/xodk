// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the gamertag that is logged in, on plain values (live_messages.hpp).

#include "live_messages.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <iterator>
#include <xodk/runtime/files/json.hpp>
#include "live_friends.hpp"

namespace dash::live_messages {

namespace json = xodk::runtime::files::json;

namespace {

constexpr uint64_t TICKS_IN_MINUTE = 60ULL * 10'000'000;
constexpr uint64_t MINUTES_IN_DAY = 24 * 60;

std::string UpperCase(std::string_view text)
{
    std::string upper(text);
    for (char &character : upper)
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    return upper;
}

// Whether two gamertags are in this order without regard to case.
bool IsBefore(const Recipient &first, const Recipient &second)
{
    return UpperCase(first.gamertag) < UpperCase(second.gamertag);
}

// How many characters text, which is UTF-8, has.
size_t CountCharacters(std::string_view text)
{
    return static_cast<size_t>(std::ranges::count_if(text, [](char byte) {
        return (static_cast<unsigned char>(byte) & 0xC0) != 0x80;
    }));
}

// The day of a month and the month of a day counted from 1 January 1601.
struct Date {
    unsigned day;
    unsigned month;  // from 0
};

// 1 January 1601 begins one of the calendar's cycles of 400 years, the last years of whose centuries but the fourth
// have no leap day.
Date FindDate(uint64_t days)
{
    constexpr uint64_t DAYS_IN_YEAR = 365;
    constexpr uint64_t DAYS_IN_FOUR_YEARS = 4 * DAYS_IN_YEAR + 1;
    constexpr uint64_t DAYS_IN_CENTURY = 25 * DAYS_IN_FOUR_YEARS - 1;
    constexpr uint64_t DAYS_IN_CYCLE = 4 * DAYS_IN_CENTURY + 1;
    days %= DAYS_IN_CYCLE;
    uint64_t century = std::min<uint64_t>(days / DAYS_IN_CENTURY, 3);
    days -= century * DAYS_IN_CENTURY;
    uint64_t fourYears = days / DAYS_IN_FOUR_YEARS;
    days -= fourYears * DAYS_IN_FOUR_YEARS;
    uint64_t year = std::min<uint64_t>(days / DAYS_IN_YEAR, 3);
    days -= year * DAYS_IN_YEAR;
    bool isLeapYear = year == 3 && (fourYears != 24 || century == 3);
    std::array<unsigned, 12> monthDays{31, isLeapYear ? 29U : 28U, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned month = 0;
    while (days >= monthDays[month]) {
        days -= monthDays[month];
        month++;
    }
    return Date{static_cast<unsigned>(days) + 1, month};
}

// A time's minutes since 1601 in the time zone minutesFromUtc ahead of UTC.
uint64_t GetLocalMinutes(uint64_t time, int minutesFromUtc)
{
    return static_cast<uint64_t>(static_cast<int64_t>(time / TICKS_IN_MINUTE) + minutesFromUtc);
}

}  // namespace

// --- A chat's lines

std::string DescribeLine(const Line &line)
{
    switch (line.kind) {
    case Kind::TEXT:
        if (line.textState == TextState::WAITING)
            return "LOADING...";
        return line.textState == TextState::FAILED ? "NOT LOADED" : line.text;
    case Kind::VOICE:
        return "VOICE MESSAGE";
    case Kind::INVITE:
        return "INVITES YOU TO PLAY " + UpperCase(line.titleName);
    case Kind::ENDED_INVITE:
        return "INVITED YOU TO PLAY " + UpperCase(line.titleName);
    case Kind::FRIEND_REQUEST:
        return "FRIEND REQUEST";
    case Kind::OTHER:
        break;
    }
    return "MESSAGE FOR ANOTHER TITLE";
}

std::string FormatTime(uint64_t time, uint64_t now, int minutesFromUtc)
{
    constexpr std::array<const char *, 12> MONTHS{"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    if (time == 0)
        return "";
    uint64_t minutes = GetLocalMinutes(time, minutesFromUtc);
    unsigned minuteOfDay = static_cast<unsigned>(minutes % MINUTES_IN_DAY);
    char text[32];
    if (minutes / MINUTES_IN_DAY == GetLocalMinutes(now, minutesFromUtc) / MINUTES_IN_DAY) {
        std::snprintf(text, sizeof(text), "%02u:%02u", minuteOfDay / 60, minuteOfDay % 60);
        return text;
    }
    Date date = FindDate(minutes / MINUTES_IN_DAY);
    std::snprintf(text, sizeof(text), "%u %s %02u:%02u", date.day, MONTHS[date.month], minuteOfDay / 60, minuteOfDay % 60);
    return text;
}

std::string DescribeState(const Line &line, uint64_t now, int minutesFromUtc)
{
    if (line.own && line.delivery == Delivery::SENDING)
        return "SENDING...";
    if (line.own && line.delivery == Delivery::FAILED)
        return "NOT SENT";
    return FormatTime(line.sentTime, now, minutesFromUtc);
}

std::vector<size_t> ListChat(std::span<const Line> lines, uint64_t user)
{
    std::vector<size_t> chat;
    for (size_t index = 0; index < lines.size(); index++) {
        if (lines[index].user == user)
            chat.push_back(index);
    }
    std::ranges::stable_sort(chat, {}, [&lines](size_t index) {
        return lines[index].sentTime;
    });
    return chat;
}

// --- The INBOX tab

std::vector<Conversation> ListConversations(std::span<const Line> lines)
{
    std::vector<Conversation> conversations;
    for (const Line &line : lines) {
        auto place = std::ranges::find(conversations, line.user, &Conversation::user);
        if (place == conversations.end()) {
            conversations.push_back(Conversation{});
            place = std::prev(conversations.end());
            place->user = line.user;
        }
        if (line.unread)
            place->unreadCount++;
        // Of two lines of one time the later in the list is the newer, as in the chat.
        if (!place->gamertag.empty() && line.sentTime < place->newestTime)
            continue;
        place->gamertag = line.gamertag;
        place->newestTime = line.sentTime;
        place->preview = (line.own ? "YOU: " : "") + DescribeLine(line);
        std::ranges::replace(place->preview, '\n', ' ');
    }
    std::ranges::stable_sort(conversations, std::ranges::greater{}, &Conversation::newestTime);
    return conversations;
}

size_t CountUnread(std::span<const Line> lines)
{
    return static_cast<size_t>(std::ranges::count_if(lines, &Line::unread));
}

std::string FormatInboxTab(size_t unreadCount)
{
    return unreadCount == 0 ? "INBOX" : "INBOX (" + std::to_string(unreadCount) + ")";
}

std::string FormatDeleteQuestion(std::string_view gamertag)
{
    return "DELETE ALL MESSAGES WITH " + UpperCase(gamertag) + "?";
}

// --- The chat

ChatFocus PlaceChatFocus(std::span<const Line> lines, std::span<const size_t> chat)
{
    for (size_t row = chat.size(); row > 0; row--) {
        if (lines[chat[row - 1]].kind == Kind::INVITE)
            return ChatFocus{row - 1};
    }
    return ChatFocus{chat.size()};
}

void MoveChatFocus(ChatFocus &focus, live_profiles::Direction direction, size_t lineCount)
{
    focus.row = std::min(focus.row, lineCount);
    if (direction == live_profiles::Direction::UP && focus.row > 0)
        focus.row--;
    else if (direction == live_profiles::Direction::DOWN && focus.row < lineCount)
        focus.row++;
}

ChatFocus KeepChatFocus(ChatFocus focus, size_t linesBefore, size_t lineCount)
{
    if (focus.row >= linesBefore)
        return ChatFocus{lineCount};
    return ChatFocus{std::min(focus.row, lineCount)};
}

LineAction GetLineAction(const Line &line)
{
    if (line.kind == Kind::INVITE)
        return LineAction::ACCEPT_INVITE;
    return line.own && line.delivery == Delivery::FAILED ? LineAction::SEND_AGAIN : LineAction::NONE;
}

const char *GetLineActionLabel(LineAction action)
{
    switch (action) {
    case LineAction::ACCEPT_INVITE:
        return "ACCEPT";
    case LineAction::SEND_AGAIN:
        return "SEND AGAIN";
    case LineAction::NONE:
        break;
    }
    return "";
}

const char *GetRemoveLabel(const Line &line)
{
    if (line.kind == Kind::INVITE)
        return "DECLINE";
    return line.own && line.delivery == Delivery::SENDING ? nullptr : "DELETE";
}

// --- The page that writes to several friends

Compose OpenCompose(std::vector<Recipient> friends, std::span<const uint64_t> ticked)
{
    Compose compose;
    compose.recipients = std::move(friends);
    std::ranges::stable_sort(compose.recipients, IsBefore);
    for (Recipient &recipient : compose.recipients)
        recipient.ticked = std::ranges::find(ticked, recipient.user) != ticked.end();
    // With somebody chosen already the message comes first.
    if (compose.recipients.empty() || !ListTicked(compose).empty())
        compose.area = ComposeArea::TEXT;
    return compose;
}

void MoveComposeFocus(Compose &compose, live_profiles::Direction direction)
{
    using live_profiles::Direction;
    switch (compose.area) {
    case ComposeArea::RECIPIENT:
        if (direction == Direction::UP && compose.row > 0)
            compose.row--;
        else if (direction == Direction::DOWN && compose.row + 1 < compose.recipients.size())
            compose.row++;
        else if (direction == Direction::RIGHT)
            compose.area = ComposeArea::TEXT;
        return;
    case ComposeArea::TEXT:
        if (direction == Direction::DOWN)
            compose.area = ComposeArea::SEND;
        break;
    case ComposeArea::SEND:
        if (direction == Direction::UP)
            compose.area = ComposeArea::TEXT;
        break;
    }
    if (direction == Direction::LEFT && !compose.recipients.empty())
        compose.area = ComposeArea::RECIPIENT;
}

std::vector<uint64_t> ListTicked(const Compose &compose)
{
    std::vector<uint64_t> users;
    for (const Recipient &recipient : compose.recipients) {
        if (recipient.ticked)
            users.push_back(recipient.user);
    }
    return users;
}

std::string GetComposeProblem(const Compose &compose)
{
    if (ListTicked(compose).empty())
        return "NO FRIEND SELECTED";
    return HasText(compose.text) ? "" : "NO MESSAGE WRITTEN";
}

std::string FormatRecipients(const Compose &compose)
{
    std::vector<uint64_t> users = ListTicked(compose);
    if (users.empty())
        return "TO";
    if (users.size() > 1)
        return "TO " + std::to_string(users.size()) + " FRIENDS";
    return "TO " + UpperCase(std::ranges::find(compose.recipients, users[0], &Recipient::user)->gamertag);
}

std::string FormatTextLength(std::string_view text)
{
    return std::to_string(CountCharacters(text)) + " / " + std::to_string(MOST_TEXT_CHARACTERS);
}

bool HasText(std::string_view text)
{
    return text.find_first_not_of(" \t\r\n") != std::string_view::npos;
}

// --- What arrives

std::string FormatArrivals(const std::vector<std::string> &senders)
{
    if (senders.empty())
        return "";
    bool oneSender = std::ranges::all_of(senders, [&senders](const std::string &sender) {
        return sender == senders[0];
    });
    std::string count = senders.size() == 1 ? "MESSAGE" : std::to_string(senders.size()) + " MESSAGES";
    return oneSender ? count + " FROM " + UpperCase(senders[0]) : count;
}

// --- Failures

std::string DescribeFailure(xodk::live::Result result, uint32_t serviceCode, std::string_view description)
{
    using xodk::live::Result;
    switch (result) {
    case Result::NOT_IN_LIST:
        return "NO LONGER IN INBOX";
    case Result::TOO_LARGE:
        return "MESSAGE TOO LONG";
    case Result::SERVICE_NOT_GRANTED:
        return "NO MESSAGE SERVICE";
    default:
        return live_friends::DescribeFailure(live_friends::Change::NONE, result, serviceCode, description);
    }
}

std::string FormatRefused(const std::vector<std::string> &gamertags)
{
    std::string text = "NOT SENT TO ";
    for (size_t index = 0; index < gamertags.size(); index++)
        text += (index == 0 ? "" : ", ") + UpperCase(gamertags[index]);
    return text;
}

// --- The sent messages, on the disk

std::string WriteSent(const std::vector<SentMessage> &sent)
{
    json::Document document = json::Document::CreateArrayDocument();
    for (const SentMessage &message : sent) {
        json::Value entry = document.GetRoot().AppendObject();
        bool isSet = entry.SetUnsignedMember("sender", message.sender) == json::Result::SUCCESS
                     && entry.SetUnsignedMember("user", message.user) == json::Result::SUCCESS
                     && entry.SetStringMember("gamertag", message.gamertag) == json::Result::SUCCESS
                     && entry.SetUnsignedMember("sent", message.sentTime) == json::Result::SUCCESS
                     && entry.SetStringMember("text", message.text) == json::Result::SUCCESS;
        if (!isSet)
            return "";
    }
    std::string text;
    if (document.WriteText(json::Formatting::INDENTED, &text) != json::Result::SUCCESS)
        text.clear();
    return text;
}

std::vector<SentMessage> ReadSent(std::string_view text)
{
    std::vector<SentMessage> sent;
    json::Document document;
    if (json::Document::ParseText(text, {}, &document, nullptr) != json::Result::SUCCESS)
        return sent;
    json::Value root = document.GetRoot();
    for (size_t index = 0; index < root.CountItems(); index++) {
        json::Value entry = root.GetElement(index);
        SentMessage message;
        message.sender = entry.GetMember("sender").GetUnsignedValue(0);
        message.user = entry.GetMember("user").GetUnsignedValue(0);
        message.gamertag = entry.GetMember("gamertag").GetStringValue("");
        message.sentTime = entry.GetMember("sent").GetUnsignedValue(0);
        message.text = entry.GetMember("text").GetStringValue("");
        if (message.sender != 0 && message.user != 0 && !message.text.empty())
            sent.push_back(std::move(message));
    }
    return sent;
}

bool PruneSent(std::vector<SentMessage> &sent, uint64_t now)
{
    constexpr uint64_t TICKS_KEPT = DAYS_KEPT * MINUTES_IN_DAY * TICKS_IN_MINUTE;
    size_t before = sent.size();
    std::erase_if(sent, [now](const SentMessage &message) {
        return message.sentTime + TICKS_KEPT < now;
    });
    // From the newest back: what a sender has beyond the most is its oldest. The file is in the order of sending.
    for (size_t index = sent.size(); index > 0; index--) {
        const uint64_t sender = sent[index - 1].sender;
        size_t newer = static_cast<size_t>(std::ranges::count(std::span(sent).subspan(index), sender, &SentMessage::sender));
        if (newer >= MOST_SENT)
            sent.erase(sent.begin() + static_cast<ptrdiff_t>(index - 1));
    }
    return sent.size() != before;
}

bool DropDeletedSenders(std::vector<SentMessage> &sent, const std::vector<live_profiles::Profile> &profiles)
{
    return std::erase_if(sent, [&profiles](const SentMessage &message) {
        return std::ranges::find(profiles, message.sender, &live_profiles::Profile::id) == profiles.end();
    }) > 0;
}

}  // namespace dash::live_messages
