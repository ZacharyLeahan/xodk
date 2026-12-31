// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the gamertag that is logged in, from Live and from the file of sent ones (live_inbox.hpp).

#include "live_inbox.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <ratio>
#include <utility>
#include <xodk/live/messages.hpp>
#include <xodk/runtime/files/safe_save.hpp>
#include "activity.hpp"

namespace dash::live_inbox {

namespace files = xodk::runtime::files::safe_save;
namespace live = xodk::live;
using live_messages::Delivery;
using live_messages::Kind;
using live_messages::Line;
using live_messages::SentMessage;
using live_messages::TextState;

namespace {

enum class Work : uint8_t {
    SEND,
    MARK_READ,
    DELETE,
    READ_TEXT,  // never queued: the next text is looked for when nothing else waits
};

// A request for the service, or the one that runs.
struct Request {
    Work work = Work::READ_TEXT;
    uint32_t message = 0;                // the message's number
    std::vector<uint32_t> ownLines;      // SEND: the line of each recipient, in the order they are sent to
    std::vector<live::UserId> recipients;
    std::string text;
};

struct Inbox {
    bool started = false;
    int port = 0;
    uint64_t user = 0;
    bool listed = false;
    std::string problem;
    uint32_t revision = 0;
    std::vector<Line> lines;            // the received, the sent and the invitations
    std::vector<SentMessage> others;    // what the file holds of other gamertags
    uint32_t nextOwnLine = 1;
    std::deque<Request> queue;
    std::optional<Request> running;
    std::vector<uint32_t> known;        // the received messages that were told of (TakeArrivals)
    std::vector<uint32_t> deleted;      // those deleted here that a list fetched before the delete may still hold
    std::vector<std::string> arrivals;
    std::optional<Failure> failure;
    std::vector<std::pair<uint32_t, std::string>> titleNames;
};

Inbox inbox;

// 100 ns since 1601, UTC.
uint64_t GetLiveTime()
{
    constexpr uint64_t TICKS_TO_1970 = 116'444'736'000'000'000ULL;
    using Ticks100ns = std::chrono::duration<int64_t, std::ratio<1, 10'000'000>>;
    auto sinceEpoch = std::chrono::duration_cast<Ticks100ns>(std::chrono::system_clock::now().time_since_epoch());
    return static_cast<uint64_t>(sinceEpoch.count()) + TICKS_TO_1970;
}

void NoteChange()
{
    inbox.revision++;
}

Line *FindReceived(uint32_t message)
{
    auto place = std::ranges::find_if(inbox.lines, [message](const Line &line) {
        return !line.own && line.id == message && line.id != 0;
    });
    return place == inbox.lines.end() ? nullptr : &*place;
}

Line *FindOwn(uint32_t ownLine)
{
    auto place = std::ranges::find_if(inbox.lines, [ownLine](const Line &line) {
        return line.own && line.id == ownLine;
    });
    return place == inbox.lines.end() ? nullptr : &*place;
}

void ReportFailure(const char *title, live::Result result)
{
    const std::string detail = live_messages::DescribeFailure(result, live::GetServiceCode(), live::DescribeResult(result));
    Log(LogKind::FAILURE, "Xbox Live messages: %s: %s", title, detail.c_str());
    inbox.failure = Failure{title, detail};
}

// --- The file of sent messages

std::vector<SentMessage> LoadSent()
{
    // No file yet is no message.
    std::string text;
    if (files::ReadFileContents(live_messages::SENT_FILE, &text) != files::Result::SUCCESS)
        text.clear();
    return live_messages::ReadSent(text);
}

void SaveSent(const std::vector<SentMessage> &sent)
{
    const files::Result saved = files::ReplaceFileContents(live_messages::SENT_FILE, live_messages::WriteSent(sent));
    if (saved != files::Result::SUCCESS)
        Log(LogKind::WARNING, "%s could not be written: %s", live_messages::SENT_FILE, files::DescribeResult(saved));
}

// Writes the file: the other gamertags' messages as they were, and the ones of this gamertag that were sent.
void SaveOwn()
{
    std::vector<SentMessage> sent = inbox.others;
    std::vector<SentMessage> own;
    for (const Line &line : inbox.lines) {
        if (line.own && line.delivery == Delivery::SENT)
            own.push_back(SentMessage{inbox.user, line.user, line.gamertag, line.sentTime, line.text});
    }
    std::ranges::stable_sort(own, {}, &SentMessage::sentTime);
    sent.insert(sent.end(), own.begin(), own.end());
    static_cast<void>(live_messages::PruneSent(sent, GetLiveTime()));
    SaveSent(sent);
}

// --- What Live tells

Kind GetKind(const live::Message &message)
{
    switch (message.kind) {
    case live::MessageKind::FRIEND_REQUEST:
        return Kind::FRIEND_REQUEST;
    case live::MessageKind::INVITE:
        return Kind::ENDED_INVITE;
    case live::MessageKind::TITLE:
    case live::MessageKind::OTHER:
        break;
    }
    if (message.hasText)
        return Kind::TEXT;
    return message.hasVoice ? Kind::VOICE : Kind::OTHER;
}

std::string FindName(uint32_t titleId)
{
    auto place = std::ranges::find(inbox.titleNames, titleId, &std::pair<uint32_t, std::string>::first);
    return place == inbox.titleNames.end() ? std::string() : place->second;
}

// Reads the service's list into the lines: a message the lines hold keeps its text, one the list no longer has goes,
// and an unread one that was not told of before is an arrival.
void ReadList()
{
    static std::array<live::Message, live::MAX_MESSAGES> messages;
    const size_t count = live::GetMessages(inbox.port, messages);
    std::vector<Line> lines;
    std::vector<uint32_t> listed;
    for (const live::Message &message : std::span(messages).first(count)) {
        listed.push_back(message.id);
        if (std::ranges::find(inbox.deleted, message.id) != inbox.deleted.end())
            continue;
        const Line *before = FindReceived(message.id);
        Line line;
        if (before != nullptr) {
            line = *before;
        } else {
            line.id = message.id;
            line.user = message.sender;
            line.gamertag = message.gamertag.data();
            line.sentTime = message.sentTime;
            line.kind = GetKind(message);
            line.textState = line.kind == Kind::TEXT ? TextState::WAITING : TextState::LOADED;
            line.unread = !message.read;
            line.titleId = message.titleId;
            line.titleName = FindName(message.titleId);
        }
        // A mark that is still on its way is not undone by the list.
        line.unread = line.unread && !message.read;
        // The friends list tells of a request and of an invitation in its own toast.
        const bool isNew = std::ranges::find(inbox.known, message.id) == inbox.known.end();
        if (isNew && line.unread && line.kind != Kind::ENDED_INVITE && line.kind != Kind::FRIEND_REQUEST)
            inbox.arrivals.push_back(line.gamertag);
        lines.push_back(std::move(line));
    }
    std::ranges::copy_if(inbox.lines, std::back_inserter(lines), [](const Line &line) {
        return line.own || line.kind == Kind::INVITE;
    });
    inbox.lines = std::move(lines);
    inbox.known = std::move(listed);
    std::erase_if(inbox.deleted, [](uint32_t message) {
        return std::ranges::find(inbox.known, message) == inbox.known.end();
    });
    NoteChange();
}

// The end of a send: what became of it for each recipient.
void EndSend(const Request &request, live::Result result)
{
    std::vector<std::string> refused;
    for (size_t index = 0; index < request.ownLines.size(); index++) {
        Line *line = FindOwn(request.ownLines[index]);
        if (line == nullptr)
            continue;
        const live::Result reached = result == live::Result::SUCCESS ? live::GetMessageSendResult(inbox.port, index) : result;
        line->delivery = reached == live::Result::SUCCESS ? Delivery::SENT : Delivery::FAILED;
        if (reached != live::Result::SUCCESS)
            refused.push_back(line->gamertag);
    }
    if (result != live::Result::SUCCESS)
        ReportFailure(live_messages::NOT_SENT, result);
    else if (!refused.empty())
        inbox.failure = Failure{live_messages::NOT_SENT, live_messages::FormatRefused(refused)};
    else
        Log(LogKind::INFO, "Xbox Live messages: sent to %u", static_cast<unsigned>(request.ownLines.size()));
    SaveOwn();
}

void EndReadText(const Request &request, live::Result result)
{
    Line *line = FindReceived(request.message);
    if (line == nullptr)
        return;
    static std::array<char, live::MESSAGE_TEXT_BYTES> text;
    if (result == live::Result::SUCCESS && live::GetMessageText(inbox.port, request.message, text)) {
        line->text = text.data();
        line->textState = TextState::LOADED;
    } else {
        line->textState = TextState::FAILED;
    }
}

void EndRequest(live::Result result)
{
    if (!inbox.running)
        return;
    const Request request = std::move(*inbox.running);
    inbox.running.reset();
    switch (request.work) {
    case Work::SEND:
        EndSend(request, result);
        break;
    case Work::READ_TEXT:
        EndReadText(request, result);
        break;
    case Work::MARK_READ:
        // The next login shows it as unread again: nothing for the person to do.
        if (result != live::Result::SUCCESS)
            Log(LogKind::WARNING, "Xbox Live messages: not marked as read: %s", live::DescribeResult(result));
        break;
    case Work::DELETE:
        // One that another title deleted first is gone as well.
        if (result != live::Result::SUCCESS && result != live::Result::NOT_IN_LIST) {
            std::erase(inbox.deleted, request.message);
            ReportFailure(live_messages::NOT_DELETED, result);
            ReadList();
        }
        break;
    }
    NoteChange();
}

live::Result StartRequest(const Request &request)
{
    switch (request.work) {
    case Work::SEND:
        return live::SendTextMessage(inbox.port, request.recipients, request.text);
    case Work::MARK_READ:
        return live::MarkMessageRead(inbox.port, request.message);
    case Work::DELETE:
        return live::DeleteMessage(inbox.port, request.message);
    case Work::READ_TEXT:
        break;
    }
    return live::StartReadMessageText(inbox.port, request.message);
}

// The received text to fetch next, the newest first.
std::optional<Request> FindTextToRead()
{
    const Line *newest = nullptr;
    for (const Line &line : inbox.lines) {
        const bool waits = !line.own && line.kind == Kind::TEXT && line.textState == TextState::WAITING;
        if (waits && (newest == nullptr || line.sentTime > newest->sentTime))
            newest = &line;
    }
    if (newest == nullptr)
        return std::nullopt;
    Request request;
    request.message = newest->id;
    return request;
}

}  // namespace

void Start(int port, uint64_t user)
{
    inbox = Inbox{};
    inbox.started = true;
    inbox.port = port;
    inbox.user = user;
    std::vector<SentMessage> sent = LoadSent();
    static_cast<void>(live_messages::PruneSent(sent, GetLiveTime()));
    for (SentMessage &message : sent) {
        if (message.sender != user) {
            inbox.others.push_back(std::move(message));
            continue;
        }
        Line line;
        line.id = inbox.nextOwnLine++;
        line.user = message.user;
        line.gamertag = std::move(message.gamertag);
        line.sentTime = message.sentTime;
        line.own = true;
        line.text = std::move(message.text);
        inbox.lines.push_back(std::move(line));
    }
    const live::Result watching = live::WatchMessages(port);
    if (watching != live::Result::SUCCESS)
        inbox.problem = live_messages::DescribeFailure(watching, live::GetServiceCode(), live::DescribeResult(watching));
    NoteChange();
}

void Stop()
{
    if (!inbox.started)
        return;
    live::StopWatchingMessages(inbox.port);
    const uint32_t revision = inbox.revision;
    inbox = Inbox{};
    inbox.revision = revision + 1;
}

void HandleEvent(const live::Event &event)
{
    if (!inbox.started || event.port != inbox.port)
        return;
    if (event.kind == live::EventKind::MESSAGES_REQUEST_DONE) {
        EndRequest(event.result);
    } else if (event.kind == live::EventKind::MESSAGES_CHANGED) {
        const live::Result fetched = live::GetInboxResult(inbox.port);
        const bool failed = fetched != live::Result::SUCCESS && fetched != live::Result::RUNNING;
        inbox.problem = failed ? live_messages::DescribeFailure(fetched, live::GetServiceCode(), live::DescribeResult(fetched)) : "";
        inbox.listed = inbox.listed || !failed;
        if (failed)
            NoteChange();
        else
            ReadList();
    }
}

void TakeInvites(std::span<const live::Friend> friends)
{
    if (!inbox.started)
        return;
    std::erase_if(inbox.lines, [](const Line &line) {
        return line.kind == Kind::INVITE;
    });
    for (const live::Friend &entry : friends) {
        if (!entry.inviteReceived)
            continue;
        Line line;
        line.user = entry.id;
        line.gamertag = entry.gamertag.data();
        line.sentTime = entry.inviteTime;
        line.kind = Kind::INVITE;
        line.titleId = entry.titleId;
        line.titleName = FindName(entry.titleId);
        inbox.lines.push_back(std::move(line));
    }
    NoteChange();
}

void Step()
{
    if (!inbox.started || inbox.running)
        return;
    std::optional<Request> next;
    if (!inbox.queue.empty()) {
        next = std::move(inbox.queue.front());
        inbox.queue.pop_front();
    } else {
        next = FindTextToRead();
    }
    if (!next)
        return;
    inbox.running = std::move(next);
    const live::Result started = StartRequest(*inbox.running);
    if (started == live::Result::BUSY) {
        // The list is being fetched, or the service's delay runs: the next frame asks again.
        if (inbox.running->work != Work::READ_TEXT)
            inbox.queue.push_front(std::move(*inbox.running));
        inbox.running.reset();
        return;
    }
    // A request that needed nothing asked of the service ends at once, as one that could not start.
    if (started != live::Result::SUCCESS || live::GetMessagesRequestResult(inbox.port) != live::Result::RUNNING)
        EndRequest(started);
}

const std::vector<Line> &GetLines()
{
    return inbox.lines;
}

uint32_t GetRevision()
{
    return inbox.revision;
}

bool IsListed()
{
    return inbox.listed;
}

const std::string &GetProblem()
{
    return inbox.problem;
}

std::vector<std::string> TakeArrivals()
{
    return std::exchange(inbox.arrivals, {});
}

std::optional<Failure> TakeFailure()
{
    return std::exchange(inbox.failure, std::nullopt);
}

std::optional<uint32_t> FindUnnamedTitle()
{
    for (const Line &line : inbox.lines) {
        if ((line.kind == Kind::INVITE || line.kind == Kind::ENDED_INVITE) && line.titleName.empty())
            return line.titleId;
    }
    return std::nullopt;
}

void SetTitleName(uint32_t titleId, std::string_view name)
{
    auto place = std::ranges::find(inbox.titleNames, titleId, &std::pair<uint32_t, std::string>::first);
    if (place == inbox.titleNames.end())
        inbox.titleNames.emplace_back(titleId, name);
    else
        place->second = name;
    for (Line &line : inbox.lines) {
        if (line.titleId == titleId)
            line.titleName = name;
    }
    NoteChange();
}

void Send(const std::vector<live_messages::Recipient> &recipients, const std::string &text)
{
    if (!inbox.started || recipients.empty())
        return;
    Request request;
    request.work = Work::SEND;
    request.text = text;
    const uint64_t now = GetLiveTime();
    for (const live_messages::Recipient &recipient : recipients) {
        Line line;
        line.id = inbox.nextOwnLine++;
        line.user = recipient.user;
        line.gamertag = recipient.gamertag;
        line.sentTime = now;
        line.own = true;
        line.delivery = Delivery::SENDING;
        line.text = text;
        request.ownLines.push_back(line.id);
        request.recipients.push_back(recipient.user);
        inbox.lines.push_back(std::move(line));
    }
    inbox.queue.push_back(std::move(request));
    NoteChange();
}

void SendAgain(uint32_t ownLine)
{
    Line *line = FindOwn(ownLine);
    if (line == nullptr || line->delivery != Delivery::FAILED)
        return;
    line->delivery = Delivery::SENDING;
    line->sentTime = GetLiveTime();
    Request request;
    request.work = Work::SEND;
    request.text = line->text;
    request.ownLines.push_back(line->id);
    request.recipients.push_back(line->user);
    inbox.queue.push_back(std::move(request));
    NoteChange();
}

void MarkRead(uint64_t user)
{
    bool changed = false;
    for (Line &line : inbox.lines) {
        if (line.user != user || !line.unread)
            continue;
        line.unread = false;
        changed = true;
        Request request;
        request.work = Work::MARK_READ;
        request.message = line.id;
        inbox.queue.push_back(std::move(request));
    }
    if (changed)
        NoteChange();
}

void DeleteLine(const Line &line)
{
    // A copy: line may be one of the lines.
    const uint32_t id = line.id;
    const bool own = line.own;
    if (line.kind == Kind::INVITE || (own && line.delivery == Delivery::SENDING))
        return;
    std::erase_if(inbox.lines, [id, own](const Line &other) {
        return other.id == id && other.own == own && other.kind != Kind::INVITE;
    });
    if (own) {
        SaveOwn();
    } else {
        inbox.deleted.push_back(id);
        Request request;
        request.work = Work::DELETE;
        request.message = id;
        inbox.queue.push_back(std::move(request));
    }
    NoteChange();
}

void DeleteChat(uint64_t user)
{
    std::vector<Line> chat;
    std::ranges::copy_if(inbox.lines, std::back_inserter(chat), [user](const Line &line) {
        return line.user == user;
    });
    for (const Line &line : chat)
        DeleteLine(line);
}

void ForgetDeletedSenders(const std::vector<live_profiles::Profile> &profiles)
{
    std::vector<SentMessage> sent = LoadSent();
    if (live_messages::DropDeletedSenders(sent, profiles))
        SaveSent(sent);
    static_cast<void>(live_messages::DropDeletedSenders(inbox.others, profiles));
}

}  // namespace dash::live_inbox
