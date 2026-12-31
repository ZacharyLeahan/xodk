// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of a user's messages (<xodk/live/messages.hpp>), on the sign-in of live.cpp: for each controller port
// a client of the message service (online/messages/messages.h), made at the first call that names the port. The client
// runs one request at a time. The inbox is fetched between a title's requests, and a title's request that comes while
// it is fetched is kept here and started after it, so that a title is told BUSY for its own requests alone.

#include <xodk/live/messages.hpp>

#include <algorithm>
#include <cstring>
#include <new>
#include "live/services.h"
#include "live/sign_in.h"
#include "online/messages/messages.h"

namespace xodk::live {

namespace logon = online::logon;
namespace messages = online::messages;
namespace services = online::services;

static_assert(MAX_MESSAGES == messages::MAXIMUM_MESSAGES && MAX_MESSAGE_RECIPIENTS == messages::MAXIMUM_RECIPIENTS);
static_assert(MAX_MESSAGE_TEXT_UNITS == messages::MAXIMUM_TEXT_UNITS && GAMERTAG_BYTES == messages::GAMERTAG_BYTES + 1);

namespace {

// --- A port's messages

// The language a text names when the console's setting names none.
constexpr uint16_t LANGUAGE_ENGLISH = 1;

// What Live keeps for the user on a port.
struct PortMessages {
    PortMessages(SignIn *signIn, size_t port)
        : client(&signIn->logon, &signIn->transport, &signIn->users, port)
    {}

    messages::Messages client;
    bool isWatched = false;
    bool isFetchWanted = false;      // the inbox is to be fetched once no request runs
    Result inboxResult = Result::SUCCESS;

    // The title's request: kept while another one of the client's runs, then under way.
    messages::Request request = messages::Request::NONE;
    bool isStarted = false;
    Result requestResult = Result::SUCCESS;  // RUNNING, or how the last one ended
    MessageId message = 0;                   // the message the request is about

    // The last send, for its recipients' results.
    std::array<UserId, MAX_MESSAGE_RECIPIENTS> recipients{};
    size_t recipientCount = 0;
    Result sendResult = Result::SUCCESS;
    std::array<uint32_t, MAX_MESSAGE_RECIPIENTS> recipientCodes{};

    // The text to send, and the text fetched last with the message it is of (0: none).
    std::array<char, MESSAGE_TEXT_BYTES> sentText{};
    size_t sentTextBytes = 0;
    std::array<char, MESSAGE_TEXT_BYTES> readText{};
    size_t readTextBytes = 0;
    MessageId readMessage = 0;
};

std::array<PortMessages *, PORT_COUNT> ports{};  // made at the first call for the port, kept until Shutdown

void PushPortEvent(EventKind kind, size_t port, Result result)
{
    Event event{};
    event.kind = kind;
    event.result = result;
    event.port = static_cast<int>(port);
    PushEvent(event);
}

// The result of a request that did not start or that ended, from its client.
Result ResultOfRequest(messages::Result result, const messages::Messages &client)
{
    switch (result) {
    case messages::Result::RUNNING:
        return Result::RUNNING;
    case messages::Result::DONE:
        return Result::SUCCESS;
    case messages::Result::NOT_SIGNED_IN:
        return Result::NOT_SIGNED_IN;
    case messages::Result::SERVICE_UNAVAILABLE:
        return Result::SERVICE_NOT_GRANTED;
    case messages::Result::BUSY:
        return Result::BUSY;
    case messages::Result::INVALID_REQUEST:
        return Result::INVALID_ARGUMENT;
    case messages::Result::THROTTLED:
        return Result::THROTTLED;
    case messages::Result::SERVICE_FAILED:
        return client.GetCode() == messages::CODE_INVALID_MESSAGE_ID ? Result::NOT_IN_LIST : ResultOfServiceCode(client.GetCode());
    case messages::Result::REQUEST_FAILED:
        // The request got no reply: how its connection to the service ended says why.
        return client.GetCode() == services::CODE_THROTTLED ? Result::THROTTLED : ResultOfCall(client.GetCallResult());
    case messages::Result::IDLE:
        break;
    }
    return Result::FAILED;
}

// The messages of the user on a port, made when there are none; null with *why set when the port has no user with an
// inbox. Called with the lock.
PortMessages *OpenPort(int port, Result *why)
{
    if (port < 0 || port >= PORT_COUNT) {
        *why = Result::INVALID_ARGUMENT;
        return nullptr;
    }
    SignIn *signIn = GetSignIn();
    const size_t index = static_cast<size_t>(port);
    if (!IsSignedIn() || signIn->logon.GetUsers()[index].userId == 0) {
        *why = Result::NOT_SIGNED_IN;
        return nullptr;
    }
    if (!HasOwnUser(index)) {
        *why = Result::GUEST_NOT_ALLOWED;
        return nullptr;
    }
    const logon::ServiceState service = signIn->logon.GetService(logon::SERVICE_MESSAGING).state;
    if (service != logon::ServiceState::GRANTED) {
        *why = service == logon::ServiceState::NOT_ANSWERED ? Result::SERVICE_UNREACHABLE : Result::SERVICE_NOT_GRANTED;
        return nullptr;
    }
    if (ports[index] == nullptr)
        ports[index] = new (std::nothrow) PortMessages(signIn, index);
    if (ports[index] == nullptr)
        *why = Result::OUT_OF_MEMORY;
    return ports[index];
}

// The same for a request of the title's, of which one is under way at a time. Called with the lock.
PortMessages *OpenPortForRequest(int port, Result *why)
{
    PortMessages *state = OpenPort(port, why);
    if (state != nullptr && state->requestResult == Result::RUNNING) {
        *why = Result::BUSY;
        return nullptr;
    }
    return state;
}

// The messages of a port for a question about them; null when there are none.
PortMessages *FindPort(int port)
{
    return port >= 0 && port < PORT_COUNT ? ports[static_cast<size_t>(port)] : nullptr;
}

// The messages of a port for a request about one of the inbox, whose summary it gives; null with *why set when there is
// no such message or the request cannot be made. Called with the lock.
PortMessages *OpenPortForMessage(int port, MessageId message, messages::Summary *summary, Result *why)
{
    PortMessages *state = OpenPortForRequest(port, why);
    if (state == nullptr)
        return nullptr;
    const messages::Summary *found = state->client.FindMessage(message);
    if (found == nullptr) {
        *why = Result::NOT_IN_LIST;
        return nullptr;
    }
    *summary = *found;
    return state;
}

// --- Running the requests

// The end of the title's request: its result, and for a send each recipient's.
void EndRequest(size_t port, Result result)
{
    PortMessages &state = *ports[port];
    if (state.request == messages::Request::SEND) {
        state.sendResult = result;
        for (size_t index = 0; result == Result::SUCCESS && index < state.recipientCount; index++)
            state.recipientCodes[index] = state.client.GetSendResult(state.recipients[index]);
    } else if (state.request == messages::Request::DETAILS && result == Result::SUCCESS) {
        const std::optional<std::string_view> text = state.client.GetText();
        state.readMessage = text ? state.message : 0;
        state.readTextBytes = text ? std::min(text->size(), state.readText.size() - 1) : 0;
        if (text)
            std::memcpy(state.readText.data(), text->data(), state.readTextBytes);
        else
            result = Result::INVALID_REPLY;
    }
    state.request = messages::Request::NONE;
    state.isStarted = false;
    state.requestResult = result;
    PushPortEvent(EventKind::MESSAGES_REQUEST_DONE, port, result);
}

// Starts the title's request that is kept.
messages::Result StartKept(PortMessages &state, logon::Milliseconds now)
{
    switch (state.request) {
    case messages::Request::SEND: {
        const uint16_t language = GetConsoleLanguage();
        return state.client.StartSendText(std::span(state.recipients).first(state.recipientCount),
                                          std::string_view(state.sentText.data(), state.sentTextBytes), language != 0 ? language : LANGUAGE_ENGLISH, now);
    }
    case messages::Request::DETAILS:
        return state.client.StartDetails(state.message, now);
    case messages::Request::SET_FLAGS:
        return state.client.StartMarkRead(state.message, now);
    default:
        break;
    }
    return state.client.StartDelete(state.message, now);
}

// Keeps a request of the title's, which the next step starts.
Result KeepRequest(PortMessages *state, messages::Request request, MessageId message)
{
    state->request = request;
    state->isStarted = false;
    state->message = message;
    state->requestResult = Result::RUNNING;
    return Result::SUCCESS;
}

void StepPort(size_t port, logon::Milliseconds now)
{
    PortMessages &state = *ports[port];
    const bool wasFetching = state.client.GetRequest() == messages::Request::LIST && state.client.GetResult() == messages::Result::RUNNING;
    const messages::Result ended = state.client.Update(now);
    if (ended == messages::Result::RUNNING)
        return;
    if (state.isStarted) {
        EndRequest(port, ResultOfRequest(ended, state.client));
    } else if (wasFetching) {
        state.inboxResult = ResultOfRequest(ended, state.client);
        Log(LogLevel::STATES, "the inbox of the user on port %u: %u messages, \"%s\"", static_cast<unsigned>(port),
            static_cast<unsigned>(state.client.GetInbox().size()), DescribeResult(state.inboxResult));
        PushPortEvent(EventKind::MESSAGES_CHANGED, port, state.inboxResult);
    }
    if (state.isWatched && state.client.TakeNotice())
        state.isFetchWanted = true;
    // The title's request goes first: the person waits for it.
    if (state.request != messages::Request::NONE) {
        const messages::Result started = StartKept(state, now);
        state.isStarted = started == messages::Result::RUNNING;
        if (!state.isStarted)
            EndRequest(port, ResultOfRequest(started, state.client));
    } else if (state.isFetchWanted) {
        state.isFetchWanted = false;
        const messages::Result started = state.client.StartList(now);
        state.inboxResult = ResultOfRequest(started, state.client);
        if (started != messages::Result::RUNNING)
            PushPortEvent(EventKind::MESSAGES_CHANGED, port, state.inboxResult);
    }
}

}  // namespace

// --- The messages' part of the sign-in (live/sign_in.h)

void StepMessages(logon::Milliseconds now)
{
    for (size_t port = 0; port < ports.size() && IsSignedIn(); port++) {
        if (ports[port] != nullptr)
            StepPort(port, now);
    }
}

void EndMessagesOfSignIn()
{
    for (size_t port = 0; port < ports.size(); port++) {
        PortMessages *state = ports[port];
        if (state == nullptr)
            continue;
        state->client.Reset();
        state->isWatched = false;
        state->isFetchWanted = false;
        state->inboxResult = Result::NOT_SIGNED_IN;
        state->readMessage = 0;
        if (state->requestResult == Result::RUNNING)
            EndRequest(port, Result::NOT_SIGNED_IN);
    }
}

void ForgetMessages()
{
    for (PortMessages *&state : ports) {
        delete state;
        state = nullptr;
    }
}

// --- The inbox

Result WatchMessages(int port)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::SUCCESS;
    PortMessages *state = OpenPort(port, &why);
    if (state == nullptr)
        return why;
    // What the gateway has told so far is in the list that is fetched now.
    static_cast<void>(state->client.TakeNotice());
    state->isWatched = true;
    state->isFetchWanted = true;
    state->inboxResult = Result::RUNNING;
    return Result::SUCCESS;
}

void StopWatchingMessages(int port)
{
    if (PortMessages *state = FindPort(port)) {
        state->isWatched = false;
        state->isFetchWanted = false;
    }
}

size_t GetMessages(int port, std::span<Message> output)
{
    const PortMessages *state = FindPort(port);
    if (state == nullptr || !IsSignedIn())
        return 0;
    ServiceLock lock;
    const uint64_t now = GetSystemTime();
    size_t count = 0;
    for (const messages::Summary &summary : state->client.GetInbox()) {
        if (count == output.size())
            break;
        if (messages::IsExpired(summary, now))
            continue;
        Message &message = output[count++];
        message = Message{};
        message.id = summary.id;
        message.kind = MessageKind::OTHER;
        if (summary.type == messages::TYPE_TITLE)
            message.kind = MessageKind::TITLE;
        else if (summary.type == messages::TYPE_FRIEND_REQUEST)
            message.kind = MessageKind::FRIEND_REQUEST;
        else if (summary.type == messages::TYPE_INVITE)
            message.kind = MessageKind::INVITE;
        message.sender = summary.sender;
        message.gamertag = summary.gamertag;
        message.titleId = summary.titleId;
        message.sentTime = summary.sentTime;
        message.hasText = (summary.flags & messages::FLAG_TEXT) != 0;
        message.hasVoice = (summary.flags & messages::FLAG_VOICE) != 0;
        message.read = (summary.flags & messages::FLAG_READ) != 0;
    }
    return count;
}

Result GetInboxResult(int port)
{
    const PortMessages *state = FindPort(port);
    return state != nullptr ? state->inboxResult : Result::NOT_SIGNED_IN;
}

// --- The title's requests

Result SendTextMessage(int port, std::span<const UserId> recipients, std::string_view text)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::SUCCESS;
    PortMessages *state = OpenPortForRequest(port, &why);
    if (state == nullptr)
        return why;
    const UserId sender = GetSignIn()->logon.GetUsers()[static_cast<size_t>(port)].userId;
    const std::optional<size_t> units = messages::CountTextUnits(text);
    if (!units || *units == 0 || *units > MAX_MESSAGE_TEXT_UNITS || recipients.empty() || recipients.size() > MAX_MESSAGE_RECIPIENTS)
        return Result::INVALID_ARGUMENT;
    if (std::ranges::find(recipients, sender) != recipients.end() || std::ranges::find(recipients, UserId{0}) != recipients.end())
        return Result::INVALID_ARGUMENT;
    std::ranges::copy(recipients, state->recipients.begin());
    state->recipientCount = recipients.size();
    state->sendResult = Result::RUNNING;
    std::memcpy(state->sentText.data(), text.data(), text.size());
    state->sentTextBytes = text.size();
    return KeepRequest(state, messages::Request::SEND, 0);
}

Result GetMessageSendResult(int port, size_t index)
{
    const PortMessages *state = FindPort(port);
    if (state == nullptr || index >= state->recipientCount)
        return Result::INVALID_ARGUMENT;
    if (state->sendResult != Result::SUCCESS)
        return state->sendResult;
    return state->recipientCodes[index] == 0 ? Result::SUCCESS : Result::SERVICE_FAILED;
}

Result StartReadMessageText(int port, MessageId message)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::SUCCESS;
    messages::Summary summary;
    PortMessages *state = OpenPortForMessage(port, message, &summary, &why);
    if (state == nullptr)
        return why;
    if ((summary.flags & messages::FLAG_TEXT) == 0 || summary.detailsBytes == 0)
        return Result::INVALID_ARGUMENT;
    return KeepRequest(state, messages::Request::DETAILS, message);
}

bool GetMessageText(int port, MessageId message, std::span<char> text)
{
    const PortMessages *state = FindPort(port);
    if (state == nullptr || text.empty() || message == 0 || state->readMessage != message)
        return false;
    // Cut before the byte that begins a character, never inside one.
    size_t bytes = std::min(state->readTextBytes, text.size() - 1);
    while (bytes > 0 && bytes < state->readTextBytes && (static_cast<uint8_t>(state->readText[bytes]) & 0xC0) == 0x80)
        bytes--;
    std::memcpy(text.data(), state->readText.data(), bytes);
    text[bytes] = '\0';
    return true;
}

Result MarkMessageRead(int port, MessageId message)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::SUCCESS;
    messages::Summary summary;
    PortMessages *state = OpenPortForMessage(port, message, &summary, &why);
    if (state == nullptr)
        return why;
    if ((summary.flags & messages::FLAG_READ) != 0)
        return Result::SUCCESS;
    return KeepRequest(state, messages::Request::SET_FLAGS, message);
}

Result DeleteMessage(int port, MessageId message)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::SUCCESS;
    messages::Summary summary;
    PortMessages *state = OpenPortForMessage(port, message, &summary, &why);
    return state == nullptr ? why : KeepRequest(state, messages::Request::DELETE, message);
}

Result GetMessagesRequestResult(int port)
{
    const PortMessages *state = FindPort(port);
    return state != nullptr ? state->requestResult : Result::SUCCESS;
}

}  // namespace xodk::live
