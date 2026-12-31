// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The message service of a sign-in: what a user's inbox holds, a message's properties (its text among them), sending
// to several users, marking and deleting. messages.cpp builds the requests and reads the replies, on spans alone;
// inbox.cpp runs them over the sign-in's connections, one request at a time for each user. The service has one path,
// and each request starts with the presence service's 32-byte message header.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include "online/gateway/gateway.h"
#include "online/logon/logon.h"
#include "online/presence/presence.h"
#include "online/services/services.h"

namespace xodk::online::messages {

using Milliseconds = logon::Milliseconds;

// --- The service's limits

inline constexpr std::string_view SERVICE_PATH = "/xpnfront/xmessaging.srf";
inline constexpr size_t MAXIMUM_MESSAGES = 125;
inline constexpr size_t MAXIMUM_RECIPIENTS = 100;
inline constexpr size_t MAXIMUM_DETAILS_BYTES = 4096;
inline constexpr size_t MAXIMUM_TEXT_UNITS = 255;
inline constexpr size_t GAMERTAG_BYTES = 15;

// --- Codes

inline constexpr uint32_t CODE_FAILED = 0x80004005;
inline constexpr uint32_t CODE_SERVER_ERROR = 0x8015000A;
inline constexpr uint32_t CODE_INVALID_MESSAGE_ID = 0x80155A01;

[[nodiscard]] constexpr bool IsFailureCode(uint32_t code)
{
    return static_cast<int32_t>(code) < 0;
}

// --- The messages on the wire

// A message's type. A title's own messages, a text message among them, are of the first.
inline constexpr uint8_t TYPE_TITLE = 1;
inline constexpr uint8_t TYPE_FRIEND_REQUEST = 2;
inline constexpr uint8_t TYPE_INVITE = 3;

// A message's flags. The sender says that a message has a text; the reader refuses one whose flag and properties do
// not agree.
inline constexpr uint32_t FLAG_VOICE = 0x04;
inline constexpr uint32_t FLAG_TEXT = 0x08;
inline constexpr uint32_t FLAG_READ = 0x10;

// How long a text message waits for its reader.
inline constexpr uint16_t TEXT_MINUTES_TO_EXPIRY = 7 * 24 * 60;

// What a request's header takes from the sign-in.
struct RequestHead {
    uint32_t number = 0;
    std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> identification{};
};

// A message as the service lists it, without its properties.
struct Summary {
    uint64_t sender = 0;
    uint64_t context = 0;
    uint64_t sentTime = 0;         // 100 ns since 1601, UTC
    uint32_t id = 0;
    uint32_t flags = 0;
    uint32_t titleId = 0;          // the title that sent it
    uint16_t minutesToExpiry = 0;  // from sentTime
    uint16_t detailsBytes = 0;     // the size of its properties
    uint8_t type = 0;
    std::array<char, GAMERTAG_BYTES + 1> gamertag{};
};

// Whether a message's time is over at now (100 ns since 1601, UTC).
[[nodiscard]] bool IsExpired(const Summary &summary, uint64_t now);

// The sizes of the requests and of the largest replies.
inline constexpr size_t LIST_REQUEST_BYTES = 0x28;
inline constexpr size_t MESSAGE_REQUEST_BYTES = 0x34;  // the details' and the flags'; a delete's is shorter
inline constexpr size_t DELETE_REQUEST_BYTES = 0x30;
inline constexpr size_t SEND_REQUEST_FIXED_BYTES = 0x4E;
inline constexpr size_t LIST_REPLY_BYTES = 0x1A8A;

// The room a text takes as a message's properties: UTF-8 of MAXIMUM_TEXT_UNITS units with its zero byte, and the rest
// of the block.
inline constexpr size_t TEXT_DETAILS_BYTES = 4 + 2 * 4 + 2 + MAXIMUM_TEXT_UNITS * 3 + 1 + 4;

// The UTF-16 units text takes; none when text is not UTF-8 or holds a zero byte.
[[nodiscard]] std::optional<size_t> CountTextUnits(std::string_view text);

// The properties of a message with a text and its language (the console's number for it), into output. Returns their
// size; 0 when output is too small.
[[nodiscard]] size_t BuildTextDetails(std::string_view text, uint32_t language, std::span<std::byte> output);

// The text among a message's properties, without its zero byte. None when there is none or the block is malformed.
[[nodiscard]] std::optional<std::string_view> FindText(std::span<const std::byte> details);

struct SendRequest {
    uint64_t sender = 0;
    std::array<char, GAMERTAG_BYTES + 1> gamertag{};
    uint32_t titleId = 0;
    uint32_t flags = 0;
    uint16_t minutesToExpiry = 0;
    uint8_t type = TYPE_TITLE;
    std::span<const uint64_t> recipients;
    std::span<const std::byte> details;
};

// Each builds a request into output and returns its size; 0 when output is too small.
[[nodiscard]] size_t BuildListRequest(const RequestHead &head, uint64_t user, std::span<std::byte> output);
[[nodiscard]] size_t BuildSendRequest(const RequestHead &head, const SendRequest &request, std::span<std::byte> output);
[[nodiscard]] size_t BuildDetailsRequest(const RequestHead &head, uint64_t user, uint32_t message, std::span<std::byte> output);
[[nodiscard]] size_t BuildSetFlagsRequest(const RequestHead &head, uint64_t user, uint32_t message, uint32_t flags, std::span<std::byte> output);
[[nodiscard]] size_t BuildDeleteRequest(const RequestHead &head, uint64_t user, uint32_t message, std::span<std::byte> output);

// Each reads a reply's body and returns 0 or the code it fails with: the service's own, or CODE_SERVER_ERROR for a
// reply that is cut short, of another type or against the format's rules.

// The list; count is how many of summaries it filled. More than summaries holds are left out. A failure changes neither.
[[nodiscard]] uint32_t ReadListReply(std::span<const std::byte> reply, std::span<Summary> summaries, size_t *count);

// The message with its properties, which stay in reply.
[[nodiscard]] uint32_t ReadDetailsReply(std::span<const std::byte> reply, Summary *summary, std::span<const std::byte> *details);

[[nodiscard]] uint32_t ReadSendReply(std::span<const std::byte> reply);

// After ReadSendReply gave 0: what became of the message for a recipient: 0, or the code it was refused with
// (CODE_FAILED for a recipient the reply does not name).
[[nodiscard]] uint32_t FindSendResult(std::span<const std::byte> reply, uint64_t recipient);

[[nodiscard]] uint32_t ReadSetFlagsReply(std::span<const std::byte> reply);
[[nodiscard]] uint32_t ReadDeleteReply(std::span<const std::byte> reply);

// --- The gateway's notice

// The notifications that count a user's new and deleted messages: three extra words each, the messages' ids.
inline constexpr uint8_t NOTIFICATION_NEW_MESSAGES = 3;
inline constexpr uint8_t NOTIFICATION_DELETED_MESSAGES = 11;
inline constexpr uint8_t NOTIFICATION_MESSAGE_WORDS = 3;
// The version both start at: the first new message after a sign-in is version 2.
inline constexpr uint32_t NO_NEWS_VERSION = 1;

// --- The client

enum class Request : uint8_t {
    NONE,
    LIST,
    SEND,
    DETAILS,
    SET_FLAGS,
    DELETE,
};

enum class Result : uint8_t {
    IDLE,                 // no request
    RUNNING,
    DONE,                 // the service answered the request
    NOT_SIGNED_IN,        // the sign-in is not established
    SERVICE_UNAVAILABLE,  // the sign-in was not granted the message service
    BUSY,                 // the user's request before is under way: nothing was started
    INVALID_REQUEST,      // the request cannot be sent: too many recipients, too long a text
    THROTTLED,            // the service forbids a request of this kind so soon
    REQUEST_FAILED,       // the request got no reply: GetCallResult says why
    SERVICE_FAILED,       // the service answered with a failure: GetCode has it
};

[[nodiscard]] const char *DescribeResult(Result result);

// One user's requests to the message service, one at a time, and the user's inbox as last listed.
class Messages {
public:
    // logon, transport and presence outlive the client; port is the user's controller port.
    Messages(logon::Logon *logon, services::ServiceTransport *transport, presence::Presence *presence, size_t port);
    ~Messages();
    Messages(const Messages &) = delete;
    Messages &operator=(const Messages &) = delete;

    // Each starts a request at now: RUNNING, or why not. DONE takes effect in the inbox: LIST replaces it, SET_FLAGS and
    // DELETE change the message in it.
    [[nodiscard]] Result StartList(Milliseconds now);
    [[nodiscard]] Result StartSendText(std::span<const uint64_t> recipients, std::string_view text, uint32_t language, Milliseconds now);
    [[nodiscard]] Result StartDetails(uint32_t message, Milliseconds now);
    [[nodiscard]] Result StartMarkRead(uint32_t message, Milliseconds now);
    [[nodiscard]] Result StartDelete(uint32_t message, Milliseconds now);

    // One step, after the sign-in's own. Returns GetResult.
    Result Update(Milliseconds now);

    // The sign-in ended: the request under way ends without a result, and the inbox is empty.
    void Reset();

    [[nodiscard]] Request GetRequest() const;
    [[nodiscard]] Result GetResult() const;
    [[nodiscard]] uint32_t GetCode() const;
    [[nodiscard]] services::CallResult GetCallResult() const;

    // True once for each time the gateway told of new or deleted messages.
    [[nodiscard]] bool TakeNotice();

    // The inbox, the newest message first.
    [[nodiscard]] std::span<const Summary> GetInbox() const;
    [[nodiscard]] const Summary *FindMessage(uint32_t message) const;

    // After a send that is DONE, until the next request: what became of it for a recipient (FindSendResult).
    [[nodiscard]] uint32_t GetSendResult(uint64_t recipient) const;

    // After details that are DONE, until the next request: the message's text; none when it has none.
    [[nodiscard]] std::optional<std::string_view> GetText() const;

private:
    // The kinds of requests the service delays apart from each other.
    enum class ThrottleKind : uint8_t {
        LIST_AND_DELETE,
        SEND,
        DETAILS_AND_FLAGS,
        COUNT,
    };

    [[nodiscard]] static ThrottleKind GetThrottleKind(Request kind);
    [[nodiscard]] Result Prepare();
    [[nodiscard]] RequestHead MakeHead();
    [[nodiscard]] uint64_t GetUserId() const;
    Result Begin(Request kind, uint32_t message, size_t requestBytes, Milliseconds now);
    void SendRequest(Milliseconds now);
    void TakeReply();
    void TakeList(std::span<const std::byte> reply);
    [[nodiscard]] uint32_t GetNoticeVersion(uint8_t index) const;

    logon::Logon *logon;
    services::ServiceTransport *transport;
    presence::Presence *presence;
    size_t port;
    std::array<services::Throttle, static_cast<size_t>(ThrottleKind::COUNT)> throttles;

    services::Call call;
    Request request = Request::NONE;
    Result result = Result::IDLE;
    uint32_t code = 0;
    uint32_t requestMessage = 0;  // the message a request is about
    bool isCallStarted = false;
    Milliseconds startAt{0};
    size_t requestSize = 0;

    std::array<Summary, MAXIMUM_MESSAGES> inbox{};
    size_t inboxCount = 0;
    uint32_t newVersion = NO_NEWS_VERSION;  // the notices taken so far
    uint32_t deletedVersion = NO_NEWS_VERSION;

    std::array<std::byte, SEND_REQUEST_FIXED_BYTES + MAXIMUM_RECIPIENTS * sizeof(uint64_t) + TEXT_DETAILS_BYTES> requestBuffer{};
    std::array<std::byte, LIST_REPLY_BYTES> replyBuffer{};
};

}  // namespace xodk::online::messages
