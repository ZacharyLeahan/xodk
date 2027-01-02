// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A signed-in user's messages: text messages sent to up to 100 users at a time, and the inbox the service keeps for the
// user, where they wait whether the user is signed in or not. Every call names the controller port of the user it is
// for, is made from the thread that calls live::Update while signed in, and none waits for the service. The C API is
// <xodk/live/messages.h>.
//
//     live::Result watching = live::WatchMessages(0);
//     ...on MESSAGES_CHANGED:
//     std::array<live::Message, live::MAX_MESSAGES> messages;
//     size_t count = live::GetMessages(0, messages);
//     ...a message's text, then MESSAGES_REQUEST_DONE:
//     live::Result reading = live::StartReadMessageText(0, messages[0].id);
//     std::array<char, live::MESSAGE_TEXT_BYTES> text;
//     if (live::GetMessageText(0, messages[0].id, text))
//         ...
//     live::Result sending = live::SendTextMessage(0, recipients, "See you at eight");
//
// A user's own requests (a send, a text, a mark, a delete) run one at a time for each user: a call that answers
// SUCCESS has started one or found nothing to do, and MESSAGES_REQUEST_DONE and GetMessagesRequestResult say how one
// ended. A second one meanwhile answers BUSY.
//
// The service sends a message to each recipient on its own: a recipient sees the sender and not the other recipients,
// so there are no group conversations. It keeps no copy for the sender. A message stays in the recipient's inbox until
// it is deleted or expires; the inbox is the user's own and is shared by all titles: titleId says which title sent a
// message. Friend requests and invitations to a session are answered with <xodk/live/friends.hpp>, whether the inbox
// holds a message about them or not.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <xodk/live/live.hpp>

namespace xodk::live {

inline constexpr size_t MAX_MESSAGES = 125;
inline constexpr size_t MAX_MESSAGE_RECIPIENTS = 100;

// The longest text of a message, in UTF-16 units: a character outside the Basic Multilingual Plane counts as two.
inline constexpr size_t MAX_MESSAGE_TEXT_UNITS = 255;
// The room any message's text takes as UTF-8, with its terminating zero.
inline constexpr size_t MESSAGE_TEXT_BYTES = MAX_MESSAGE_TEXT_UNITS * 3 + 1;

// Tells a message from the others of the same inbox.
using MessageId = uint32_t;

enum class MessageKind : uint8_t {
    TITLE,           // a title's own: a text message is one, as hasText says
    FRIEND_REQUEST,  // the sender asked to be friends
    INVITE,          // the sender invited the user to a session of titleId
    OTHER,           // the service's own, a team's or a competition's
};

// What the inbox says of a message; its text is fetched on its own (StartReadMessageText).
struct Message {
    MessageId id;
    MessageKind kind;
    UserId sender;
    std::array<char, GAMERTAG_BYTES> gamertag;  // the sender's
    uint32_t titleId;    // the title that sent it
    uint64_t sentTime;   // 100 ns since 1601, UTC
    bool hasText;
    bool hasVoice;
    bool read;           // marked as read, by this title or another
};

// Starts keeping the inbox of the user on a port current: it is fetched now and each time the service tells of a new
// message, and MESSAGES_CHANGED says when to read it again. NOT_SIGNED_IN, GUEST_NOT_ALLOWED, SERVICE_NOT_GRANTED when
// the service has no messages (GetServiceStatus(Service::MESSAGES)), INVALID_ARGUMENT for a port that does not exist,
// OUT_OF_MEMORY: a user's messages take 22 KB at the user's first call of this header, kept until live::Shutdown.
[[nodiscard]] Result WatchMessages(int port);

// Stops fetching. The inbox stays as it was read last.
void StopWatchingMessages(int port);

// The inbox as last fetched, the newest message first. Returns how many were written; 0 while not signed in or before
// the first MESSAGES_CHANGED.
[[nodiscard]] size_t GetMessages(int port, std::span<Message> messages);

// Whether the inbox could be fetched: RUNNING, SUCCESS, or why the last fetch failed. A fetch that failed is tried
// again when the service next tells of a message, and by WatchMessages.
[[nodiscard]] Result GetInboxResult(int port);

// Sends text (UTF-8, 1 to MAX_MESSAGE_TEXT_UNITS units) to 1 to MAX_MESSAGE_RECIPIENTS users. INVALID_ARGUMENT for a
// text or a number of users outside those limits, text that is not UTF-8, or the user's own id. The request ends with
// SUCCESS when the service took it, and GetMessageSendResult then says which recipients it reached.
[[nodiscard]] Result SendTextMessage(int port, std::span<const UserId> recipients, std::string_view text);

// What became of the user's last SendTextMessage for the recipient at index in its list: RUNNING, SUCCESS,
// SERVICE_FAILED for a recipient the service refused (an unknown user, one who blocked the sender, a full inbox), or the
// failure of the request itself. INVALID_ARGUMENT for an index beyond the list.
[[nodiscard]] Result GetMessageSendResult(int port, size_t index);

// Fetches a message's text. NOT_IN_LIST for a message the inbox does not hold, INVALID_ARGUMENT for one without text.
[[nodiscard]] Result StartReadMessageText(int port, MessageId message);

// The text fetched last, when it is this message's: UTF-8 with a terminating zero, cut between two characters when text
// is shorter than MESSAGE_TEXT_BYTES. False when another message's text, or none, was fetched last.
[[nodiscard]] bool GetMessageText(int port, MessageId message, std::span<char> text);

// Marks a message as read, for every title. NOT_IN_LIST as above; SUCCESS without a request for one that is marked.
[[nodiscard]] Result MarkMessageRead(int port, MessageId message);

// Takes a message out of the inbox, for every title. NOT_IN_LIST as above.
[[nodiscard]] Result DeleteMessage(int port, MessageId message);

// RUNNING, SUCCESS, or why the user's last request failed. SUCCESS before the first one.
[[nodiscard]] Result GetMessagesRequestResult(int port);

}  // namespace xodk::live
