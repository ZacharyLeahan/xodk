// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// One user's client of the message service (online/messages/messages.h). The inbox is listed whole each time the gateway
// tells of a change: a list is one small request, and a message that arrives needs no request of its own then.

#include "online/messages/messages.h"

#include <algorithm>

namespace xodk::online::messages {

namespace {

constexpr uint32_t HTTP_STATUS_OK = 200;
constexpr Milliseconds TIMEOUT{30'000};

// The throttle flags each kind of request starts with; the last bit is one that only debug builds of the service's own
// client act on.
constexpr uint32_t WAITING_FLAGS = services::THROTTLE_FLAG_DELAY | 0x08;
constexpr uint32_t SEND_FLAGS = services::THROTTLE_FLAG_FAIL | 0x08;

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::IDLE:
        return "no request";
    case Result::RUNNING:
        return "waiting for the message service";
    case Result::DONE:
        return "the message service answered";
    case Result::NOT_SIGNED_IN:
        return "not signed in";
    case Result::SERVICE_UNAVAILABLE:
        return "the message service is not available to this sign-in";
    case Result::BUSY:
        return "a message request is under way";
    case Result::INVALID_REQUEST:
        return "the message request cannot be sent";
    case Result::THROTTLED:
        return "the message service forbids a request so soon";
    case Result::REQUEST_FAILED:
        return "the message request failed";
    case Result::SERVICE_FAILED:
        return "the message service answered with a failure";
    }
    return "unknown";
}

Messages::Messages(logon::Logon *logon, services::ServiceTransport *transport, presence::Presence *presence, size_t port)
    : logon(logon), transport(transport), presence(presence), port(port),
      throttles{services::Throttle(WAITING_FLAGS), services::Throttle(SEND_FLAGS), services::Throttle(WAITING_FLAGS)}
{}

Messages::~Messages()
{
    transport->Release(&call);
}

// --- Starting a request

Messages::ThrottleKind Messages::GetThrottleKind(Request kind)
{
    if (kind == Request::SEND)
        return ThrottleKind::SEND;
    return kind == Request::LIST || kind == Request::DELETE ? ThrottleKind::LIST_AND_DELETE : ThrottleKind::DETAILS_AND_FLAGS;
}

// IDLE when a request may be built, else why not. One that is under way goes on.
Result Messages::Prepare()
{
    if (result == Result::RUNNING)
        return Result::BUSY;
    request = Request::NONE;
    code = 0;
    const bool isSignedIn = logon->GetResult() == logon::Result::ESTABLISHED && logon->HasAssociation() && GetUserId() != 0;
    result = isSignedIn ? Result::IDLE : Result::NOT_SIGNED_IN;
    return result;
}

RequestHead Messages::MakeHead()
{
    return RequestHead{presence->TakeRequestNumber(), logon->GetConsoleDescription().identification};
}

uint64_t Messages::GetUserId() const
{
    return logon->GetUsers()[port].userId;
}

Result Messages::Begin(Request kind, uint32_t message, size_t requestBytes, Milliseconds now)
{
    if (requestBytes == 0) {
        result = Result::INVALID_REQUEST;
        return result;
    }
    const services::ThrottleDecision decision = throttles[static_cast<size_t>(GetThrottleKind(kind))].Admit(now);
    if (decision.admission == services::Admission::FAIL) {
        result = Result::THROTTLED;
        code = services::CODE_THROTTLED;
        return result;
    }
    request = kind;
    requestMessage = message;
    requestSize = requestBytes;
    result = Result::RUNNING;
    isCallStarted = false;
    startAt = now + decision.wait;
    if (startAt <= now)
        SendRequest(now);
    return result;
}

void Messages::SendRequest(Milliseconds now)
{
    isCallStarted = true;
    const services::CallResult started = transport->StartCall(&call, logon::SERVICE_MESSAGING, SERVICE_PATH, std::span(requestBuffer).first(requestSize),
                                                              replyBuffer, now, TIMEOUT);
    if (started == services::CallResult::RUNNING)
        return;
    result = started == services::CallResult::SERVICE_UNAVAILABLE ? Result::SERVICE_UNAVAILABLE : Result::REQUEST_FAILED;
    code = CODE_FAILED;
}

Result Messages::StartList(Milliseconds now)
{
    if (Result ready = Prepare(); ready != Result::IDLE)
        return ready;
    return Begin(Request::LIST, 0, BuildListRequest(MakeHead(), GetUserId(), requestBuffer), now);
}

Result Messages::StartSendText(std::span<const uint64_t> recipients, std::string_view text, uint32_t language, Milliseconds now)
{
    if (Result ready = Prepare(); ready != Result::IDLE)
        return ready;
    const std::optional<size_t> units = CountTextUnits(text);
    if (!units || *units == 0 || *units > MAXIMUM_TEXT_UNITS || recipients.empty() || recipients.size() > MAXIMUM_RECIPIENTS) {
        result = Result::INVALID_REQUEST;
        return result;
    }
    std::array<std::byte, TEXT_DETAILS_BYTES> details;
    const size_t detailsBytes = BuildTextDetails(text, language, details);
    messages::SendRequest send;
    send.sender = GetUserId();
    std::ranges::copy(std::span(logon->GetAccount(port).gamertag).first(GAMERTAG_BYTES), send.gamertag.begin());
    send.titleId = logon->GetTitleIdentity().titleId;
    send.flags = FLAG_TEXT;
    send.minutesToExpiry = TEXT_MINUTES_TO_EXPIRY;
    send.recipients = recipients;
    send.details = std::span(details).first(detailsBytes);
    return Begin(Request::SEND, 0, BuildSendRequest(MakeHead(), send, requestBuffer), now);
}

Result Messages::StartDetails(uint32_t message, Milliseconds now)
{
    if (Result ready = Prepare(); ready != Result::IDLE)
        return ready;
    return Begin(Request::DETAILS, message, BuildDetailsRequest(MakeHead(), GetUserId(), message, requestBuffer), now);
}

Result Messages::StartMarkRead(uint32_t message, Milliseconds now)
{
    if (Result ready = Prepare(); ready != Result::IDLE)
        return ready;
    return Begin(Request::SET_FLAGS, message, BuildSetFlagsRequest(MakeHead(), GetUserId(), message, FLAG_READ, requestBuffer), now);
}

Result Messages::StartDelete(uint32_t message, Milliseconds now)
{
    if (Result ready = Prepare(); ready != Result::IDLE)
        return ready;
    return Begin(Request::DELETE, message, BuildDeleteRequest(MakeHead(), GetUserId(), message, requestBuffer), now);
}

// --- The reply

void Messages::TakeList(std::span<const std::byte> reply)
{
    code = ReadListReply(reply, inbox, &inboxCount);
    // The newest first; of two sent in one second the one with the higher number.
    std::ranges::sort(std::span(inbox).first(inboxCount), [](const Summary &first, const Summary &second) {
        return first.sentTime != second.sentTime ? first.sentTime > second.sentTime : first.id > second.id;
    });
}

// A failure the reply's head names is the request's; without one only status 200 with a body that reads is an answer.
void Messages::TakeReply()
{
    const services::ReplyHead &head = call.GetReplyHead();
    throttles[static_cast<size_t>(GetThrottleKind(request))].TakeReply(head);
    const std::span<const std::byte> reply = call.GetReplyBody();
    Summary *known = nullptr;
    for (Summary &summary : std::span(inbox).first(inboxCount)) {
        if (summary.id == requestMessage && requestMessage != 0)
            known = &summary;
    }
    code = 0;
    if (head.hasServiceCode && IsFailureCode(head.serviceCode)) {
        code = head.serviceCode;
    } else if (head.status != HTTP_STATUS_OK) {
        code = CODE_SERVER_ERROR;
    } else if (request == Request::LIST) {
        TakeList(reply);
    } else if (request == Request::SEND) {
        code = ReadSendReply(reply);
    } else if (request == Request::DETAILS) {
        Summary summary;
        std::span<const std::byte> details;
        code = ReadDetailsReply(reply, &summary, &details);
        if (code == 0 && known != nullptr)
            known->flags = summary.flags;
    } else if (request == Request::SET_FLAGS) {
        code = ReadSetFlagsReply(reply);
        if (code == 0 && known != nullptr)
            known->flags |= FLAG_READ;
    } else {
        code = ReadDeleteReply(reply);
        if (code == 0 && known != nullptr) {
            std::move(known + 1, inbox.data() + inboxCount, known);
            inboxCount--;
        }
    }
    result = code == 0 ? Result::DONE : Result::SERVICE_FAILED;
}

Result Messages::Update(Milliseconds now)
{
    if (result != Result::RUNNING)
        return result;
    if (!isCallStarted) {
        if (now >= startAt)
            SendRequest(now);
        return result;
    }
    const services::CallResult ended = call.GetResult();
    if (ended == services::CallResult::RUNNING)
        return result;
    if (ended == services::CallResult::COMPLETE) {
        TakeReply();
        return result;
    }
    code = call.GetCode(CODE_FAILED);
    result = Result::REQUEST_FAILED;
    return result;
}

void Messages::Reset()
{
    transport->Release(&call);
    request = Request::NONE;
    result = Result::IDLE;
    inboxCount = 0;
    newVersion = NO_NEWS_VERSION;
    deletedVersion = NO_NEWS_VERSION;
}

Request Messages::GetRequest() const
{
    return request;
}

Result Messages::GetResult() const
{
    return result;
}

uint32_t Messages::GetCode() const
{
    return code;
}

services::CallResult Messages::GetCallResult() const
{
    return call.GetResult();
}

// --- What the client knows

// The version of a notification of messages; NO_NEWS_VERSION while the gateway has sent none.
uint32_t Messages::GetNoticeVersion(uint8_t index) const
{
    gateway::Notification notification;
    return presence->GetNotifications(port).Get(index, NOTIFICATION_MESSAGE_WORDS, &notification) ? notification.version : NO_NEWS_VERSION;
}

bool Messages::TakeNotice()
{
    const uint32_t newest = GetNoticeVersion(NOTIFICATION_NEW_MESSAGES);
    const uint32_t deleted = GetNoticeVersion(NOTIFICATION_DELETED_MESSAGES);
    const bool changed = newest != newVersion || deleted != deletedVersion;
    newVersion = newest;
    deletedVersion = deleted;
    return changed;
}

std::span<const Summary> Messages::GetInbox() const
{
    return std::span(inbox).first(inboxCount);
}

const Summary *Messages::FindMessage(uint32_t message) const
{
    const std::span<const Summary> listed = GetInbox();
    const auto place = std::ranges::find(listed, message, &Summary::id);
    return place == listed.end() ? nullptr : &*place;
}

uint32_t Messages::GetSendResult(uint64_t recipient) const
{
    if (request != Request::SEND || result != Result::DONE)
        return CODE_FAILED;
    return FindSendResult(call.GetReplyBody(), recipient);
}

std::optional<std::string_view> Messages::GetText() const
{
    if (request != Request::DETAILS || result != Result::DONE)
        return std::nullopt;
    Summary summary;
    std::span<const std::byte> details;
    if (ReadDetailsReply(call.GetReplyBody(), &summary, &details) != 0)
        return std::nullopt;
    return FindText(details);
}

}  // namespace xodk::online::messages
