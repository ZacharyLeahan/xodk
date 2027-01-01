live_messages
=============

![screenshot](screenshot.png)

*An inbox with an invitation that waits, a message that is open and the reply sent to it.*

The stored account used last at the console's service (`ChooseAccount`, as in `live_sign_in`) signs in to Xbox Live, and
the title shows what waits for the user through `xodk::live` ([`docs/live.md`](../../../docs/live.md), "Messages" and
"Friends"). The left panel lists the invitations and friend requests that want an answer, which come from the friends
list, then the messages, the newest first and the unread ones with a dot. The right panel shows the selected entry, a
message's text once it is opened, and the message sent last with what became of it at each recipient.

- **Reading:** `WatchMessages` keeps the inbox current and `GetMessages` lists it on `MESSAGES_CHANGED`. A text is
  fetched when its message is opened (`StartReadMessageText`), and the message is then marked as read.
- **Writing:** a reply goes to the sender, a new message to every friend ticked on a page. `SendTextMessage` sends it, and
  `GetMessageSendResult` says for each recipient whether the service delivered it.
- **Answering:** `AnswerFriendRequest` and `AnswerInvite`. An invitation belongs to the title that sent it, such as
  `live_friends`: accepting it writes a record to the hard disk, and that title joins its session when it is started
  within 15 minutes (`TakeAcceptedInvite`).
- **Notifications:** the badges at the top right are `GetNotifications`, and NEW INVITATION ends once the invitation has
  been selected (`AcknowledgeNewInvite`).

`inbox.cpp` has all of the Live part, with the queue that Live's one request at a time needs; `main.cpp` is the screen and
the buttons.

**Writes to the console:** a sign-in changes the hard disk as the service's own client library does: the machine's
account in the configuration sector when the service makes a new one, tickets and sign-in times under `E:\CACHE`, and the
clock when a server reports it too far off. This sample also writes the user's friends list to the files under `E:\CACHE`
that every title shares, and the record of an accepted invitation. Run it on a console whose accounts and clock may change.

**Writes to the service:** opening a message marks it as read and X deletes it, for every title and dashboard the user
signs in with. A message sent cannot be taken back. Answers change the account's friends list and tell the inviting
friend.

**Controls:** D-pad up and down pick the row. A reads a message, and replies to the one that is open; X deletes it, after
a question. On an invitation or a friend request A accepts and X declines. Y writes a new message: A ticks a friend,
START opens the keyboard, B goes back. BACK ends the title.

**Needs to run:** a console with a stored account (`live_account` makes one), and a service with messages reachable
through the console's DNS servers. An account with a pass code is not signed in. A second console with a friend's account
sends something to answer.
The rules for a Live title of your own: [`agents/live.md`](../../../agents/live.md).

Written for XODK.
