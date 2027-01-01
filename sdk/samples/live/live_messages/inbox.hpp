// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What waits for the signed-in user at the service, as one list: the invitations and friend requests that want an answer
// (<xodk/live/friends.hpp>), then the messages (<xodk/live/messages.hpp>), the newest first. Live runs one request about a
// user's messages at a time, so the requests wait here in a queue.

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/friends.hpp>
#include <xodk/live/live.hpp>
#include <xodk/live/messages.hpp>

namespace inbox {

// The user's controller port.
inline constexpr int PORT = 0;

enum class EntryKind : uint8_t {
    INVITE,          // a friend's invitation to a session: waits for an answer
    FRIEND_REQUEST,  // waits for an answer
    MESSAGE,
};

// A row of the list.
struct Entry {
    EntryKind kind = EntryKind::MESSAGE;
    xodk::live::UserId user = 0;  // who sent it
    std::string gamertag;
    std::string detail;           // what it is, or when it was sent
    std::string when;             // the time in full; empty for a friend request, which has none
    bool isUnread = false;
    uint32_t titleId = 0;         // the title that sent a message, or an invitation's title
    xodk::live::MessageId message = 0;  // MESSAGE only
    bool hasText = false;
};

// A friend a message can be sent to.
struct Recipient {
    xodk::live::UserId user = 0;
    std::string gamertag;
    bool isChosen = false;
};

// One recipient of the message sent last, and what became of it there.
struct Delivery {
    std::string gamertag;
    xodk::live::Result result = xodk::live::Result::RUNNING;
};

enum class Work : uint8_t {
    SEND,
    READ_TEXT,
    MARK_READ,
    DELETE,
};

struct Task {
    Work work = Work::READ_TEXT;
    xodk::live::MessageId message = 0;
    std::vector<xodk::live::UserId> recipients;  // SEND
    std::string text;                            // SEND
};

struct Inbox {
    std::vector<Entry> entries;
    size_t unreadCount = 0;
    std::vector<Recipient> friends;  // the confirmed friends

    // The message that is open. Its text is fetched on its own.
    xodk::live::MessageId openMessage = 0;
    bool isTextLoaded = false;
    std::string text;

    // The message sent last. The service keeps no copy for the sender.
    std::string sentText;
    std::vector<Delivery> deliveries;

    std::deque<Task> tasks;  // the first one runs
    bool isTaskRunning = false;

    std::string status;      // what happened last, in words
    std::string arrival;     // what has just arrived, for a toast: the screen shows it and clears it
    std::vector<xodk::live::MessageId> known;
    bool wasListed = false;  // the inbox was read before: what is new from now on has arrived
};

// Starts keeping the inbox and the friends list of the signed-in user current.
void Watch(Inbox &inbox);

// The sign-in ended: nothing is listed and nothing waits any more.
void Clear(Inbox &inbox);

// Takes an event of Live's. Returns whether the list changed.
bool HandleEvent(Inbox &inbox, const xodk::live::Event &event);

// Opens a message: its text is fetched, and it is marked as read once the text is there.
void OpenMessage(Inbox &inbox, const Entry &entry);

void DeleteMessage(Inbox &inbox, xodk::live::MessageId message);

// Sends text to each of the recipients.
void SendText(Inbox &inbox, std::span<const Recipient> recipients, std::string_view text);

// Answers an invitation or a friend request.
void Answer(Inbox &inbox, const Entry &entry, bool isAccepted);

}  // namespace inbox
