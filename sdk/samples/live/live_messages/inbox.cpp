// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The signed-in user's messages, requests and invitations (inbox.hpp).

#include "inbox.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <xodk/ui/ui.hpp>

namespace inbox {

namespace live = xodk::live;

namespace {

// --- The words

// A failure in the words of the screen.
std::string DescribeFailure(live::Result result)
{
    switch (result) {
    case live::Result::BUSY:
        return "ANOTHER REQUEST IS STILL UNDER WAY";
    case live::Result::SERVICE_NOT_GRANTED:
        return "THE SERVICE HAS NO MESSAGES";
    case live::Result::NOT_IN_LIST:
        return "IT IS NO LONGER THERE";
    case live::Result::TIMED_OUT:
        return "THE SERVICE DID NOT ANSWER IN TIME";
    case live::Result::NOT_SIGNED_IN:
        return "NOT SIGNED IN";
    case live::Result::SERVICE_FAILED: {
        char text[48];
        std::snprintf(text, sizeof(text), "THE SERVICE REFUSED, CODE 0x%08lX", static_cast<unsigned long>(live::GetServiceCode()));
        return text;
    }
    default:
        return xodk::ui::UpperCase(std::string(live::DescribeResult(result)));
    }
}

void SetStatus(Inbox &inbox, const char *what, live::Result result = live::Result::SUCCESS)
{
    inbox.status = what;
    if (result != live::Result::SUCCESS)
        inbox.status += ": " + DescribeFailure(result);
}

// A time of Live's (100 ns since 1601, UTC) as "31 DEC 14:02 UTC".
std::string FormatTime(uint64_t time)
{
    constexpr uint64_t TICKS_A_SECOND = 10'000'000;
    constexpr uint64_t SECONDS_TO_1970 = 11'644'473'600;
    uint64_t seconds = time / TICKS_A_SECOND;
    if (seconds < SECONDS_TO_1970)
        return {};
    std::time_t unixTime = static_cast<std::time_t>(seconds - SECONDS_TO_1970);
    std::tm parts{};
    char text[32];
    if (gmtime_r(&unixTime, &parts) == nullptr || std::strftime(text, sizeof(text), "%d %b %H:%M UTC", &parts) == 0)
        return {};
    return xodk::ui::UpperCase(std::string(text));
}

// What a message is, when it has no text to open.
const char *DescribeKind(const live::Message &message)
{
    if (message.kind == live::MessageKind::INVITE)
        return "AN INVITATION THAT ENDED";
    if (message.kind == live::MessageKind::FRIEND_REQUEST)
        return "A FRIEND REQUEST THAT ENDED";
    return message.hasVoice ? "A VOICE MESSAGE" : "A MESSAGE WITHOUT TEXT";
}

// --- The list

// Whether an invitation or a request of this user waits at the top of the list already.
bool IsWaiting(const Inbox &inbox, live::UserId user, EntryKind kind)
{
    return std::ranges::any_of(inbox.entries, [user, kind](const Entry &entry) {
        return entry.user == user && entry.kind == kind;
    });
}

// The invitations and requests that wait come from the friends list, which alone can answer them; a service may put a
// message beside them in the inbox, which is listed only once nothing waits.
void AddWaiting(Inbox &inbox)
{
    static std::array<live::Friend, live::MAX_FRIENDS> friends;
    size_t count = live::GetFriends(PORT, friends);
    std::vector<Recipient> confirmed;
    for (const live::Friend &entry : std::span(friends).first(count)) {
        if (entry.inviteReceived)
            inbox.entries.push_back({.kind = EntryKind::INVITE, .user = entry.id, .gamertag = entry.gamertag.data(), .detail = "INVITES YOU",
                                     .when = FormatTime(entry.inviteTime), .isUnread = true, .titleId = entry.titleId});
        if (entry.requestReceived)
            inbox.entries.push_back({.kind = EntryKind::FRIEND_REQUEST, .user = entry.id, .gamertag = entry.gamertag.data(),
                                     .detail = "WANTS TO BE A FRIEND", .isUnread = true});
        if (entry.requestReceived || entry.requestSent)
            continue;
        auto before = std::ranges::find(inbox.friends, entry.id, &Recipient::user);
        confirmed.push_back({entry.id, entry.gamertag.data(), before != inbox.friends.end() && before->isChosen});
    }
    std::ranges::sort(confirmed, {}, &Recipient::gamertag);
    inbox.friends = std::move(confirmed);
}

void AddMessages(Inbox &inbox)
{
    static std::array<live::Message, live::MAX_MESSAGES> messages;
    size_t count = live::GetMessages(PORT, messages);
    std::vector<live::MessageId> listed;
    inbox.unreadCount = 0;
    for (const live::Message &message : std::span(messages).first(count)) {
        listed.push_back(message.id);
        if (message.kind == live::MessageKind::INVITE && IsWaiting(inbox, message.sender, EntryKind::INVITE))
            continue;
        if (message.kind == live::MessageKind::FRIEND_REQUEST && IsWaiting(inbox, message.sender, EntryKind::FRIEND_REQUEST))
            continue;
        std::string when = FormatTime(message.sentTime);
        inbox.entries.push_back({.kind = EntryKind::MESSAGE, .user = message.sender, .gamertag = message.gamertag.data(),
                                 .detail = message.hasText ? when : DescribeKind(message), .when = when, .isUnread = !message.read,
                                 .titleId = message.titleId, .message = message.id, .hasText = message.hasText});
        if (!message.read)
            inbox.unreadCount++;
        bool isNew = inbox.wasListed && std::ranges::find(inbox.known, message.id) == inbox.known.end();
        if (isNew && !message.read && message.hasText)
            inbox.arrival = std::string("MESSAGE FROM ") + message.gamertag.data();
    }
    inbox.known = std::move(listed);
}

void RefreshEntries(Inbox &inbox)
{
    inbox.entries.clear();
    AddWaiting(inbox);
    AddMessages(inbox);
}

// --- The queue

live::Result StartTask(const Task &task)
{
    switch (task.work) {
    case Work::SEND:
        return live::SendTextMessage(PORT, task.recipients, task.text);
    case Work::READ_TEXT:
        return live::StartReadMessageText(PORT, task.message);
    case Work::MARK_READ:
        return live::MarkMessageRead(PORT, task.message);
    case Work::DELETE:
        return live::DeleteMessage(PORT, task.message);
    }
    return live::Result::INVALID_ARGUMENT;
}

// A send ended: the request's own result says whether the service took it, and each recipient has one of its own.
void EndSend(Inbox &inbox, live::Result result)
{
    size_t reached = 0;
    for (size_t index = 0; index < inbox.deliveries.size(); index++) {
        inbox.deliveries[index].result = result == live::Result::SUCCESS ? live::GetMessageSendResult(PORT, index) : result;
        if (inbox.deliveries[index].result == live::Result::SUCCESS)
            reached++;
    }
    if (result != live::Result::SUCCESS)
        SetStatus(inbox, "MESSAGE NOT SENT", result);
    else
        SetStatus(inbox, reached == inbox.deliveries.size() ? "MESSAGE SENT" : reached == 0 ? "MESSAGE REFUSED" : "MESSAGE NOT SENT TO EVERYONE");
}

// A text arrived, or did not: an unread message the player has opened is marked as read, for every title.
void EndReadText(Inbox &inbox, live::MessageId message, live::Result result)
{
    static std::array<char, live::MESSAGE_TEXT_BYTES> text;
    if (result != live::Result::SUCCESS || !live::GetMessageText(PORT, message, text)) {
        SetStatus(inbox, "TEXT NOT READ", result);
        return;
    }
    if (message == inbox.openMessage) {
        inbox.text = text.data();
        inbox.isTextLoaded = true;
    }
    auto entry = std::ranges::find(inbox.entries, message, &Entry::message);
    if (entry != inbox.entries.end() && entry->isUnread)
        inbox.tasks.push_back({.work = Work::MARK_READ, .message = message});
}

void EndTask(Inbox &inbox, live::Result result)
{
    Task task = std::move(inbox.tasks.front());
    inbox.tasks.pop_front();
    inbox.isTaskRunning = false;
    switch (task.work) {
    case Work::SEND:
        EndSend(inbox, result);
        break;
    case Work::READ_TEXT:
        EndReadText(inbox, task.message, result);
        break;
    case Work::MARK_READ:
        if (result != live::Result::SUCCESS)
            SetStatus(inbox, "NOT MARKED AS READ", result);
        break;
    case Work::DELETE:
        SetStatus(inbox, result == live::Result::SUCCESS ? "MESSAGE DELETED" : "MESSAGE NOT DELETED", result);
        break;
    }
}

// Starts the first task that waits, when none runs. One that cannot start ends at once.
void RunTasks(Inbox &inbox)
{
    while (!inbox.isTaskRunning && !inbox.tasks.empty()) {
        live::Result started = StartTask(inbox.tasks.front());
        if (started == live::Result::SUCCESS)
            inbox.isTaskRunning = true;
        else
            EndTask(inbox, started);
    }
}

}  // namespace

void Watch(Inbox &inbox)
{
    live::Result friends = live::WatchFriends(PORT);
    live::Result messages = live::WatchMessages(PORT);
    SetStatus(inbox, "SIGNED IN");
    if (friends != live::Result::SUCCESS)
        SetStatus(inbox, "FRIENDS LIST NOT WATCHED", friends);
    else if (messages != live::Result::SUCCESS)
        SetStatus(inbox, "INBOX NOT WATCHED", messages);
    RefreshEntries(inbox);
}

void Clear(Inbox &inbox)
{
    std::string status = std::move(inbox.status);
    inbox = Inbox{};
    inbox.status = std::move(status);
}

bool HandleEvent(Inbox &inbox, const live::Event &event)
{
    switch (event.kind) {
    case live::EventKind::MESSAGES_CHANGED:
        if (live::Result fetched = live::GetInboxResult(PORT); fetched != live::Result::SUCCESS && fetched != live::Result::RUNNING)
            SetStatus(inbox, "INBOX NOT READ", fetched);
        RefreshEntries(inbox);
        inbox.wasListed = true;
        return true;
    case live::EventKind::MESSAGES_REQUEST_DONE:
        if (inbox.isTaskRunning)
            EndTask(inbox, event.result);
        RunTasks(inbox);
        RefreshEntries(inbox);
        return true;
    case live::EventKind::FRIENDS_CHANGED:
        RefreshEntries(inbox);
        return true;
    case live::EventKind::INVITE_RECEIVED:
        inbox.arrival = "A FRIEND INVITES YOU TO PLAY";
        return false;
    case live::EventKind::FRIENDS_REQUEST_DONE:
        if (event.result != live::Result::SUCCESS)
            SetStatus(inbox, "ANSWER NOT SENT", event.result);
        return false;
    default:
        return false;
    }
}

void OpenMessage(Inbox &inbox, const Entry &entry)
{
    inbox.openMessage = entry.message;
    inbox.isTextLoaded = false;
    inbox.text.clear();
    inbox.tasks.push_back({.work = entry.hasText ? Work::READ_TEXT : Work::MARK_READ, .message = entry.message});
    RunTasks(inbox);
}

void DeleteMessage(Inbox &inbox, live::MessageId message)
{
    if (message == inbox.openMessage)
        inbox.openMessage = 0;
    inbox.tasks.push_back({.work = Work::DELETE, .message = message});
    RunTasks(inbox);
}

void SendText(Inbox &inbox, std::span<const Recipient> recipients, std::string_view text)
{
    // The results of a send belong to the one under way: the next one waits for it in the title.
    auto isSend = [](const Task &task) {
        return task.work == Work::SEND;
    };
    if (std::ranges::any_of(inbox.tasks, isSend)) {
        SetStatus(inbox, "MESSAGE NOT SENT", live::Result::BUSY);
        return;
    }
    Task task{.work = Work::SEND, .text = std::string(text)};
    inbox.sentText = text;
    inbox.deliveries.clear();
    for (const Recipient &recipient : recipients) {
        task.recipients.push_back(recipient.user);
        inbox.deliveries.push_back({recipient.gamertag});
    }
    SetStatus(inbox, "SENDING");
    inbox.tasks.push_back(std::move(task));
    RunTasks(inbox);
}

void Answer(Inbox &inbox, const Entry &entry, bool isAccepted)
{
    live::Result answered = live::Result::SUCCESS;
    const char *done = "";
    if (entry.kind == EntryKind::INVITE) {
        // The invitation is to another title: Live writes it down on the hard disk, and that title joins its session at its
        // start (live::TakeAcceptedInvite).
        answered = live::AnswerInvite(PORT, entry.user, isAccepted ? live::InviteAnswer::ACCEPT : live::InviteAnswer::DECLINE);
        done = isAccepted ? "INVITATION ACCEPTED: START ITS TITLE WITHIN 15 MINUTES TO JOIN" : "INVITATION DECLINED";
    } else {
        answered = live::AnswerFriendRequest(PORT, entry.user, isAccepted ? live::RequestAnswer::ACCEPT : live::RequestAnswer::DECLINE);
        done = isAccepted ? "FRIEND REQUEST ACCEPTED" : "FRIEND REQUEST DECLINED";
    }
    SetStatus(inbox, answered == live::Result::SUCCESS ? done : "NOT ANSWERED", answered);
    RefreshEntries(inbox);
}

}  // namespace inbox
