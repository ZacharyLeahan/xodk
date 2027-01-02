// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the gamertag that is logged in, from Live (<xodk/live/messages.hpp>) and from the dash's file of sent
// ones (live_messages::SENT_FILE), as the lines the dialog shows (live_messages::Line). What the person asks for (a
// send, a delete, a chat opened) shows at once and is asked of the service in turn, since Live runs one request at a
// time; between those the texts of the received messages are fetched, the newest first. Called from the main thread.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/friends.hpp>
#include <xodk/live/live.hpp>
#include "live_messages.hpp"

namespace dash::live_inbox {

// Starts watching the inbox of user, who is signed in on port, and reads what the gamertag sent from the disk. A
// failure is GetProblem's to tell; the sent messages are there all the same.
void Start(int port, uint64_t user);

// Ends it: before Live signs out. The lines are gone.
void Stop();

// Takes one of Live's events; those that are not about messages change nothing.
void HandleEvent(const xodk::live::Event &event);

// Takes the invitations that wait for an answer from the friends list.
void TakeInvites(std::span<const xodk::live::Friend> friends);

// Starts the next request when none runs. Once a frame.
void Step();

// The lines, in no order (live_messages::ListChat sorts them), and a number that changes with them.
[[nodiscard]] const std::vector<live_messages::Line> &GetLines();
[[nodiscard]] uint32_t GetRevision();

// Whether the service has given the list, and why not when it could not; empty when it could or has yet to.
[[nodiscard]] bool IsListed();
[[nodiscard]] const std::string &GetProblem();

// The gamertags of the senders whose messages came since the last call, one for each message: after a login those that
// were unread.
[[nodiscard]] std::vector<std::string> TakeArrivals();

// A request that failed since the last call, as a notice.
struct Failure {
    std::string title;
    std::string detail;
};
[[nodiscard]] std::optional<Failure> TakeFailure();

// An invitation's title that has no name yet; SetTitleName gives a title's name to every line of it, in place of the one
// it had: a title may have been installed since.
[[nodiscard]] std::optional<uint32_t> FindUnnamedTitle();
void SetTitleName(uint32_t titleId, std::string_view name);

// Sends text to the recipients: a line in each one's chat.
void Send(const std::vector<live_messages::Recipient> &recipients, const std::string &text);

// Sends an own line again that was not sent.
void SendAgain(uint32_t ownLine);

// Marks a user's messages as read: the chat is open.
void MarkRead(uint64_t user);

// Deletes a line that is no invitation, or all of a user's.
void DeleteLine(const live_messages::Line &line);
void DeleteChat(uint64_t user);

// Drops the sent messages of gamertags that are no longer on the console.
void ForgetDeletedSenders(const std::vector<live_profiles::Profile> &profiles);

}  // namespace dash::live_inbox
