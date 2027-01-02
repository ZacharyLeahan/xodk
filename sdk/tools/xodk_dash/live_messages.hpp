// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the gamertag that is logged in (<xodk/live/messages.hpp>), as XODK Dash shows them: the INBOX tab of
// the profile dialog's right pane with a row for each user who wrote or was written to, the chat with one user, and the
// page that writes a message to several friends. An invitation to play is a line of its sender's chat. Live keeps what a
// user receives, not what a user sends, so the dash keeps the sent ones itself, for as long as the service keeps a
// message (SENT_FILE). Everything here is logic on plain values, tested on the PC (tests/xodk_dash_host): main.cpp
// talks to Live and to the disk, and screen.cpp draws.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/live/live.hpp>
#include "live_profiles.hpp"

namespace dash::live_messages {

// --- A chat's lines

enum class Kind : uint8_t {
    TEXT,
    VOICE,   // a voice message, which the dash does not play
    INVITE,  // an invitation to play that waits for an answer
    ENDED_INVITE,    // one that no longer does: answered, taken back, or its sender has left
    FRIEND_REQUEST,  // a friend request, which the FRIENDS tab answers
    OTHER,   // a message the dash has no words for: the service's own, a title's
};

// Whether a received text has been fetched.
enum class TextState : uint8_t {
    WAITING,
    LOADED,
    FAILED,
};

// What became of a message the gamertag sent.
enum class Delivery : uint8_t {
    SENT,
    SENDING,
    FAILED,
};

struct Line {
    uint32_t id = 0;           // Live's number of a received message, the dash's own of a sent one; 0 for an invitation
    uint64_t user = 0;         // the other user
    std::string gamertag;      // and its gamertag
    uint64_t sentTime = 0;     // 100 ns since 1601, UTC
    Kind kind = Kind::TEXT;
    bool own = false;          // the gamertag that is logged in sent it
    bool unread = false;
    TextState textState = TextState::LOADED;
    Delivery delivery = Delivery::SENT;  // of an own one
    std::string text;          // UTF-8, as written
    uint32_t titleId = 0;      // an invitation's title
    std::string titleName;     // and its name; empty until it is looked up
};

// What a line reads as: its text, "LOADING...", "NOT LOADED", "VOICE MESSAGE", "INVITES YOU TO PLAY NAME", "INVITED
// YOU TO PLAY NAME", "FRIEND REQUEST" or "MESSAGE FOR ANOTHER TITLE".
[[nodiscard]] std::string DescribeLine(const Line &line);

// What stands under a line: when it was sent (FormatTime), "SENDING..." or "NOT SENT".
[[nodiscard]] std::string DescribeState(const Line &line, uint64_t now, int minutesFromUtc);

// A time as a row has room for it: "14:02" on the day of now, else "30 DEC 14:02", both in the time zone that is
// minutesFromUtc ahead of UTC. Empty for 0.
[[nodiscard]] std::string FormatTime(uint64_t time, uint64_t now, int minutesFromUtc);

// The lines of one user's chat, as places in lines, the oldest first.
[[nodiscard]] std::vector<size_t> ListChat(std::span<const Line> lines, uint64_t user);

// --- The INBOX tab

// The tabs of the dialog's right pane.
enum class PaneTab : uint8_t {
    FRIENDS,
    INBOX,
};

// A row of the INBOX tab: a user with whom there are messages, with the newest line.
struct Conversation {
    uint64_t user = 0;
    std::string gamertag;
    std::string preview;    // the newest line, "YOU: " before an own one, on one line
    uint64_t newestTime = 0;
    size_t unreadCount = 0;
};

// The rows, the user with the newest line first.
[[nodiscard]] std::vector<Conversation> ListConversations(std::span<const Line> lines);

[[nodiscard]] size_t CountUnread(std::span<const Line> lines);

// The tab's name: "INBOX", or "INBOX (2)" with the number of unread messages.
[[nodiscard]] std::string FormatInboxTab(size_t unreadCount);

inline constexpr const char *NO_MESSAGES = "NO MESSAGES";
inline constexpr const char *LOADING_MESSAGES = "LOADING MESSAGES...";
inline constexpr const char *NEW_MESSAGE_BUTTON = "NEW MESSAGE";

// The question before a chat or a line is deleted: "DELETE ALL MESSAGES WITH WINGMATE?", "DELETE THIS MESSAGE?".
[[nodiscard]] std::string FormatDeleteQuestion(std::string_view gamertag);
inline constexpr const char *DELETE_LINE_QUESTION = "DELETE THIS MESSAGE?";

// --- The chat

// The highlight: a line, or the button under them (row is then the number of lines).
struct ChatFocus {
    size_t row = 0;

    [[nodiscard]] bool operator==(const ChatFocus &other) const = default;
};

// The focus of a chat that opens: the newest invitation that waits for an answer, else WRITE MESSAGE.
[[nodiscard]] ChatFocus PlaceChatFocus(std::span<const Line> lines, std::span<const size_t> chat);

void MoveChatFocus(ChatFocus &focus, live_profiles::Direction direction, size_t lineCount);

// The focus after the chat's lines were listed again: on WRITE MESSAGE when it was there, else on the line it was on
// (its place in the new list when the line is gone).
[[nodiscard]] ChatFocus KeepChatFocus(ChatFocus focus, size_t linesBefore, size_t lineCount);

// What A does on a line: answers an invitation, sends one again that was not sent.
enum class LineAction : uint8_t {
    NONE,
    ACCEPT_INVITE,
    SEND_AGAIN,
};

[[nodiscard]] LineAction GetLineAction(const Line &line);
[[nodiscard]] const char *GetLineActionLabel(LineAction action);

// What X does on it: "DECLINE" for an invitation, "DELETE" for any other line that is not being sent, else null.
[[nodiscard]] const char *GetRemoveLabel(const Line &line);

inline constexpr const char *WRITE_BUTTON = "WRITE MESSAGE";
inline constexpr const char *SEND_LABEL = "SEND";

// --- The page that writes to several friends

// The most characters a message takes.
inline constexpr size_t MOST_TEXT_CHARACTERS = 255;

struct Recipient {
    uint64_t user = 0;
    std::string gamertag;
    bool ticked = false;
};

enum class ComposeArea : uint8_t {
    RECIPIENT,
    TEXT,
    SEND,
};

struct Compose {
    std::vector<Recipient> recipients;  // the gamertag's friends, by name
    std::string text;
    ComposeArea area = ComposeArea::RECIPIENT;
    size_t row = 0;                     // the recipient's row, kept while the highlight is elsewhere
};

// The page for a list of friends, sorted by gamertag; the friends whose ids ticked holds start ticked.
[[nodiscard]] Compose OpenCompose(std::vector<Recipient> friends, std::span<const uint64_t> ticked);

// Up and down along the recipients, and from TEXT to SEND and back; right from the recipients to TEXT, left back.
void MoveComposeFocus(Compose &compose, live_profiles::Direction direction);

[[nodiscard]] std::vector<uint64_t> ListTicked(const Compose &compose);

// Why the page's SEND cannot be pressed: "NO FRIEND SELECTED", "NO MESSAGE WRITTEN"; empty when it can.
[[nodiscard]] std::string GetComposeProblem(const Compose &compose);

// "TO 3 FRIENDS", "TO WINGMATE", "TO".
[[nodiscard]] std::string FormatRecipients(const Compose &compose);

// "12 / 255": how much of a message is written.
[[nodiscard]] std::string FormatTextLength(std::string_view text);

// Whether text has a character other than white space.
[[nodiscard]] bool HasText(std::string_view text);

// --- What arrives

// The toast for messages that came, each named by its sender's gamertag: "MESSAGE FROM WINGMATE", "2 MESSAGES FROM
// WINGMATE", "3 MESSAGES"; empty for none.
[[nodiscard]] std::string FormatArrivals(const std::vector<std::string> &senders);

// --- Failures

// The notices' titles.
inline constexpr const char *NOT_SENT = "MESSAGE NOT SENT";
inline constexpr const char *NOT_DELETED = "MESSAGE NOT DELETED";

// Why messages could not be listed, sent or deleted, in the words the dialog uses for what they share with the friends
// (live_friends::DescribeFailure).
[[nodiscard]] std::string DescribeFailure(xodk::live::Result result, uint32_t serviceCode, std::string_view description);

// "NOT SENT TO WINGMATE, REDLEADER": some of a message's recipients were refused.
[[nodiscard]] std::string FormatRefused(const std::vector<std::string> &gamertags);

// --- The sent messages, on the disk

inline constexpr const char *SENT_FILE = "D:\\xodk_dash_messages.json";
// The most that are kept for a gamertag, and for how long: as long as the service keeps a message.
inline constexpr size_t MOST_SENT = 100;
inline constexpr uint64_t DAYS_KEPT = 7;

struct SentMessage {
    uint64_t sender = 0;  // the gamertag that sent it
    uint64_t user = 0;    // to whom
    std::string gamertag;
    uint64_t sentTime = 0;
    std::string text;
};

// The file's text and back. A file that is no such JSON gives nothing; an entry without a sender, a user or a text is
// left out.
[[nodiscard]] std::string WriteSent(const std::vector<SentMessage> &sent);
[[nodiscard]] std::vector<SentMessage> ReadSent(std::string_view text);

// Drops what is older than DAYS_KEPT, and each sender's oldest beyond MOST_SENT. True when something went.
bool PruneSent(std::vector<SentMessage> &sent, uint64_t now);

// Drops the messages of senders that are no longer on the console. True when something went.
bool DropDeletedSenders(std::vector<SentMessage> &sent, const std::vector<live_profiles::Profile> &profiles);

}  // namespace dash::live_messages
