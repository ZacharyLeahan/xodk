// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The message service's client (src/online/messages) on the build machine, against a simulated message service behind
// the sign-in's simulated service: every request's bytes, replies that are cut short or break the format's rules, a
// text's way from one user to another, marking, deleting, the gateway's notices, and the service's failures and delays.
// Each check prints "online_messages_host: PASS name" or "online_messages_host: FAIL name" with what it got; the exit
// status is the number of failures.

#include "online/messages/messages.h"
#include "simulated_messages.h"

constexpr char SUITE_NAME[] = "online_messages_host";
#include "service_test.h"

namespace {

using simulated::Append;
using simulated::CODE_NO_SUCH_USER;
using simulated::MakeList;
using simulated::MakeReplyHead;
using simulated::MessageService;
using simulated::StoredMessage;
using simulated::UNKNOWN_USER;

void Check(const std::string &name, messages::Result got, messages::Result wanted)
{
    Check(name, messages::DescribeResult(got), messages::DescribeResult(wanted));
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

constexpr uint64_t FIRST_USER = 0x0009000000000002;
constexpr uint64_t SECOND_USER = 0x0009000012345678;
constexpr uint32_t ENGLISH = 1;

messages::RequestHead MakeHead()
{
    messages::RequestHead head;
    head.number = 5;
    for (size_t index = 0; index < head.identification.size(); index++)
        head.identification[index] = static_cast<std::byte>(0xA0 + index);
    return head;
}

// --- The messages' bytes

void TestRequests()
{
    const std::string identification = "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3";
    std::array<std::byte, 512> buffer;
    size_t size = messages::BuildListRequest(MakeHead(), FIRST_USER, buffer);
    Check("the list request", Dump(std::span(buffer).first(size)),
          "0d000000" "08000000" "05000000" + identification + "0200000000000900");
    size = messages::BuildDetailsRequest(MakeHead(), FIRST_USER, 7, buffer);
    Check("the details request", Dump(std::span(buffer).first(size)),
          "0f000000" "14000000" "05000000" + identification + "0200000000000900" "07000000" "00000000" "00000000");
    size = messages::BuildSetFlagsRequest(MakeHead(), FIRST_USER, 7, messages::FLAG_READ, buffer);
    Check("the request that marks a message", Dump(std::span(buffer).first(size)),
          "15000000" "14000000" "05000000" + identification + "0200000000000900" "07000000" "10000000" "00000000");
    size = messages::BuildDeleteRequest(MakeHead(), FIRST_USER, 7, buffer);
    Check("the delete request", Dump(std::span(buffer).first(size)),
          "10000000" "10000000" "05000000" + identification + "0200000000000900" "07000000" "00000000");
    Check("a request that does not fit is not built", messages::BuildDeleteRequest(MakeHead(), FIRST_USER, 7, std::span(buffer).first(47)), 0);

    std::array<std::byte, messages::TEXT_DETAILS_BYTES> details;
    const size_t detailsBytes = messages::BuildTextDetails("Hi", ENGLISH, details);
    const std::string detailsDump = "0200" "0900" "c4060000" "c5040500" "0300" "486900" "01000000";
    Check("a text's properties", Dump(std::span(details).first(detailsBytes)), detailsDump);
    const std::array<uint64_t, 2> recipients = {SECOND_USER, UNKNOWN_USER};
    messages::SendRequest send;
    send.sender = FIRST_USER;
    std::ranges::copy(std::string_view("Player One"), send.gamertag.begin());
    send.titleId = TITLE_ID;
    send.flags = messages::FLAG_TEXT;
    send.minutesToExpiry = 10080;
    send.recipients = recipients;
    send.details = std::span(details).first(detailsBytes);
    size = messages::BuildSendRequest(MakeHead(), send, buffer);
    Check("the send request", Dump(std::span(buffer).first(size)),
          "11000000" "53000000" "05000000" + identification + "0200000000000900" "0000000000000000" "08000000" "6400534d" "6027" "1500" "0200" "01"
          "506c61796572204f6e650000000000" "7856341200000900" "9909000000000900" + detailsDump);
}

void TestTexts()
{
    const auto count = [](std::string_view text) {
        const std::optional<size_t> units = messages::CountTextUnits(text);
        return units ? std::to_string(*units) : std::string("refused");
    };
    Check("an empty text", count(""), "0");
    Check("a text of one, two and three bytes a character", count("a\xC3\xA9\xE2\x82\xAC"), "3");
    Check("a character outside the first plane is two units", count("\xF0\x9F\x98\x80"), "2");
    Check("a zero byte", count(std::string_view("a\0b", 3)), "refused");
    Check("a character cut short", count("a\xE2\x82"), "refused");
    Check("a character written too long", count("\xC0\xAF"), "refused");
    Check("half of a surrogate pair", count("\xED\xA0\x80"), "refused");
    Check("a character past the last one", count("\xF4\x90\x80\x80"), "refused");

    std::array<std::byte, messages::TEXT_DETAILS_BYTES> details;
    std::string longest;
    for (size_t index = 0; index < messages::MAXIMUM_TEXT_UNITS; index++)
        longest += "\xE2\x82\xAC";
    const size_t bytes = messages::BuildTextDetails(longest, ENGLISH, details);
    Check("the longest text fits", bytes, messages::TEXT_DETAILS_BYTES);
    Check("and is read back", messages::FindText(std::span(details).first(bytes)).value_or("") == longest);
    Check("one byte more does not", messages::BuildTextDetails(longest + "a", ENGLISH, details), 0);

    Bytes block(21);
    static_cast<void>(messages::BuildTextDetails("Hi", ENGLISH, block));
    const auto isRefused = [&block](size_t offset, uint8_t value) {
        Bytes changed = block;
        changed[offset] = static_cast<std::byte>(value);
        return !messages::FindText(changed);
    };
    Check("a block without a text", isRefused(4, 0xC3));
    Check("an area of another size than its block", isRefused(2, 8));
    Check("more properties than the block holds", isRefused(0, 200));
    Check("a text that starts past the area", isRefused(6, 8));
    Check("a text longer than the area", isRefused(12, 8));
    Check("a text of no bytes", isRefused(12, 0));
    Check("a text without its zero byte", isRefused(16, 'x'));
    bool readsNone = true;
    for (size_t length = 0; length < block.size(); length++) {
        const Bytes cut(block.begin(), block.begin() + static_cast<ptrdiff_t>(length));
        readsNone = readsNone && !messages::FindText(cut);
    }
    Check("a block cut anywhere", readsNone);
}

StoredMessage MakeStored(uint32_t id, uint32_t seconds)
{
    StoredMessage message;
    message.sender = FIRST_USER;
    message.seconds = seconds;
    message.id = id;
    message.flags = messages::FLAG_TEXT;
    message.titleId = TITLE_ID;
    message.minutes = 60;
    message.type = messages::TYPE_TITLE;
    message.gamertag = "Player One";
    message.details.resize(21);
    static_cast<void>(messages::BuildTextDetails("Hi", ENGLISH, message.details));
    return message;
}

void TestReplies()
{
    std::array<messages::Summary, 2> summaries;
    size_t count = 9;
    const Bytes list = MakeList({MakeStored(1, 0), MakeStored(2, 1), MakeStored(3, 2)});
    Check("a list of more messages than there is room for", messages::ReadListReply(list, summaries, &count) == 0 && count == 2);
    Check("1 January 2003", summaries[0].sentTime, 126858528000000000);
    Check("a second later", summaries[1].sentTime, 126858528010000000);
    Check("the sender's gamertag", summaries[0].gamertag.data(), "Player One");
    Check("a message in its last minute", !messages::IsExpired(summaries[0], summaries[0].sentTime + 60ULL * 60 * 10'000'000));
    Check("and after it", messages::IsExpired(summaries[0], summaries[0].sentTime + 60ULL * 60 * 10'000'000 + 1));
    StoredMessage longName = MakeStored(4, 0);
    longName.gamertag = "FifteenLetters!";
    Check("a gamertag of 15 characters", messages::ReadListReply(MakeList({longName}), summaries, &count) == 0 &&
                                             std::string(summaries[0].gamertag.data()) == "FifteenLetters!");

    count = 9;
    bool refused = true;
    for (size_t length = 0; length < list.size(); length++)
        refused = refused && messages::ReadListReply(std::span(list).first(length), summaries, &count) == messages::CODE_SERVER_ERROR;
    Check("a list cut anywhere is refused", refused);
    Check("and changes nothing", count, 9);

    const auto isRefused = [&](const std::function<void(StoredMessage &)> &change) {
        StoredMessage message = MakeStored(3, 0);
        change(message);
        return messages::ReadListReply(MakeList({MakeStored(1, 0), message}), summaries, &count) == messages::CODE_SERVER_ERROR;
    };
    Check("a message without a number", isRefused([](StoredMessage &message) {
              message.id = 0;
          }));
    Check("a number that is a failure's code", isRefused([](StoredMessage &message) {
              message.id = 0x80000001;
          }));
    Check("a team's and a competition's message at once", isRefused([](StoredMessage &message) {
              message.flags = 0xC0;
              message.context = 1;
          }));
    Check("a team's without the team", isRefused([](StoredMessage &message) {
              message.flags = 0x40;
          }));
    Check("a team recruit that is not a team's", isRefused([](StoredMessage &message) {
              message.type = 4;
          }));
    Check("properties of 3 bytes", isRefused([](StoredMessage &message) {
              message.details.resize(3);
          }));
    Check("properties of 4097 bytes", isRefused([](StoredMessage &message) {
              message.details.resize(4097);
          }));
    Check("a message without properties is taken", !isRefused([](StoredMessage &message) {
              message.details.clear();
          }));

    Bytes sent = MakeReplyHead(0x6A, 0);
    Append<uint16_t>(&sent, 2);
    Append(&sent, SECOND_USER);
    Append<uint32_t>(&sent, 12);
    Append(&sent, UNKNOWN_USER);
    Append(&sent, CODE_NO_SUCH_USER);
    Check("a send's reply", Hex(messages::ReadSendReply(sent)), "0x00000000");
    Check("the recipient who has it", Hex(messages::FindSendResult(sent, SECOND_USER)), "0x00000000");
    Check("the recipient the service refused", Hex(messages::FindSendResult(sent, UNKNOWN_USER)), "0x80151904");
    Check("one the reply does not name", Hex(messages::FindSendResult(sent, FIRST_USER)), "0x80004005");
    Check("a send's reply cut short", Hex(messages::ReadSendReply(std::span(sent).first(sent.size() - 1))), "0x8015000A");
    WriteLittleEndian<uint32_t>(sent, 0x26 + 8, 0);
    Check("a send's reply with a message number 0", Hex(messages::ReadSendReply(sent)), "0x8015000A");
    WriteLittleEndian<uint16_t>(sent, 0x24, 0);
    Check("a send's reply without recipients", Hex(messages::ReadSendReply(sent)), "0x8015000A");
    Check("a reply of another request", Hex(messages::ReadDeleteReply(MakeReplyHead(0x6E, 0))), "0x8015000A");
    Check("a reply that names a failure", Hex(messages::ReadDeleteReply(MakeReplyHead(0x69, messages::CODE_INVALID_MESSAGE_ID))), "0x80155A01");
}

// --- The client

// A console signed in with both users, and a client for each: port 0 holds the second user, port 1 the first.
struct MessagesRun {
    MessagesRun()
        : logon(console.world.GetInterfaces()), transport(&logon, &console.world.environment), presence(&logon, &transport, &console.world.environment),
          second(&logon, &transport, &presence, 0), first(&logon, &transport, &presence, 1)
    {
        console.server.answer = [this](const simulated::SeenCall &request) {
            return service.Answer(request);
        };
    }

    void Step()
    {
        console.StepFrame(logon, &transport, [this](Milliseconds now) {
            static_cast<void>(second.Update(now));
            static_cast<void>(first.Update(now));
        });
    }

    // Runs a request that was started to its end.
    [[nodiscard]] messages::Result Finish(messages::Messages &client)
    {
        for (int frame = 0; frame < 400 && client.GetResult() == messages::Result::RUNNING; frame++)
            Step();
        return client.GetResult();
    }

    [[nodiscard]] messages::Result Send(std::span<const uint64_t> recipients, std::string_view text)
    {
        static_cast<void>(first.StartSendText(recipients, text, ENGLISH, console.world.now));
        return Finish(first);
    }

    [[nodiscard]] messages::Result List(messages::Messages &client)
    {
        static_cast<void>(client.StartList(console.world.now));
        return Finish(client);
    }

    SignedInConsole console;
    MessageService service;
    logon::Logon logon;
    services::ServiceTransport transport;
    presence::Presence presence;
    messages::Messages second;
    messages::Messages first;
};

void TestMessageLife()
{
    MessagesRun run;
    World &world = run.console.world;
    Check("before the sign-in no request starts", run.first.StartList(world.now), messages::Result::NOT_SIGNED_IN);
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    const std::array<uint64_t, 2> recipients = {SECOND_USER, UNKNOWN_USER};
    Check("a text is sent to two users", run.Send(recipients, "caf\xC3\xA9"), messages::Result::DONE);
    const simulated::SeenCall sent = run.console.server.requests.back();
    Check("to the service's path and port", sent.requestLine + "|" + std::to_string(sent.port), "POST /xpnfront/xmessaging.srf HTTP/1.0|3018");
    Check("from the user on the port, with the gamertag", ReadLittleEndian<uint64_t>(sent.body, 0x20) == FIRST_USER &&
                                                              Text(std::span(sent.body).subspan(0x3F, 10)) == "Player One");
    Check("one has it", Hex(run.first.GetSendResult(SECOND_USER)), "0x00000000");
    Check("the other is unknown", Hex(run.first.GetSendResult(UNKNOWN_USER)), "0x80151904");
    Check("a second text", run.Send(std::span(recipients).first(1), "again"), messages::Result::DONE);
    Check("the sender's inbox is empty", run.List(run.first) == messages::Result::DONE && run.first.GetInbox().empty());

    Check("the recipient lists the inbox", run.List(run.second), messages::Result::DONE);
    Check("two messages", run.second.GetInbox().size(), 2);
    Check("the newest first", run.second.GetInbox()[0].id == 2 && run.second.GetInbox()[1].id == 1);
    Check("not read yet, with a text", run.second.GetInbox()[1].flags, messages::FLAG_TEXT);
    Check("the details are fetched", run.second.StartDetails(1, world.now) == messages::Result::RUNNING && run.Finish(run.second) == messages::Result::DONE);
    Check("the text as it was sent", std::string(run.second.GetText().value_or("none")), "caf\xC3\xA9");
    Check("the message is marked", run.second.StartMarkRead(1, world.now) == messages::Result::RUNNING && run.Finish(run.second) == messages::Result::DONE);
    Check("here and at the service", (run.second.FindMessage(1)->flags & messages::FLAG_READ) != 0 &&
                                         (run.service.inboxes[SECOND_USER][0].flags & messages::FLAG_READ) != 0);
    Check("there is no text after another request", !run.second.GetText());
    Check("it is deleted", run.second.StartDelete(1, world.now) == messages::Result::RUNNING && run.Finish(run.second) == messages::Result::DONE);
    Check("here and at the service", run.second.GetInbox().size() == 1 && run.second.FindMessage(1) == nullptr && run.second.FindMessage(2) != nullptr &&
                                         run.service.inboxes[SECOND_USER].size() == 1);
    Check("deleted again", run.second.StartDelete(1, world.now) == messages::Result::RUNNING && run.Finish(run.second) == messages::Result::SERVICE_FAILED);
    Check("the service has no such message", Hex(run.second.GetCode()), "0x80155A01");
    run.second.Reset();
    Check("after the sign-in the inbox is empty", run.second.GetInbox().empty());
    Check("the gateway refused no packet", world.gateway.refusedPackets, 0);
}

void TestNotices()
{
    MessagesRun run;
    const auto notify = [&run](uint8_t index, uint32_t version) {
        gateway::Notification notification;
        notification.index = index;
        notification.version = version;
        notification.wordCount = 3;
        static_cast<void>(run.presence.GetNotifications(0).Take(notification));
    };
    Check("no notice at first", !run.second.TakeNotice());
    notify(3, 1);
    Check("version 1 says that nothing is new", !run.second.TakeNotice());
    notify(3, 2);
    Check("a new message is told", run.second.TakeNotice());
    Check("once", !run.second.TakeNotice());
    Check("and not to the other user", !run.first.TakeNotice());
    notify(11, 2);
    Check("a deleted one as well", run.second.TakeNotice() && !run.second.TakeNotice());
}

void TestFailures()
{
    {
        MessagesRun run;
        World &world = run.console.world;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        const std::array<uint64_t, 1> recipient = {SECOND_USER};
        const std::vector<uint64_t> many(messages::MAXIMUM_RECIPIENTS + 1, SECOND_USER);
        Check("a text without recipients", run.Send({}, "a"), messages::Result::INVALID_REQUEST);
        Check("101 recipients", run.Send(many, "a"), messages::Result::INVALID_REQUEST);
        Check("no text", run.Send(recipient, ""), messages::Result::INVALID_REQUEST);
        Check("a text of 256 units", run.Send(recipient, std::string(256, 'a')), messages::Result::INVALID_REQUEST);
        Check("nothing was sent", run.console.server.requests.empty());
        Check("100 recipients and 255 units", run.Send(std::span(many).first(100), std::string(255, 'a')), messages::Result::DONE);
        Check("the largest list", [&run] {
            std::vector<StoredMessage> &inbox = run.service.inboxes[SECOND_USER];
            for (uint32_t id = 1000; inbox.size() < messages::MAXIMUM_MESSAGES; id++)
                inbox.push_back(MakeStored(id, 700'100'000));
            return run.List(run.second) == messages::Result::DONE && run.second.GetInbox().size() == messages::MAXIMUM_MESSAGES;
        }());
        Check("a request while one runs", run.second.StartList(world.now) == messages::Result::RUNNING &&
                                              run.second.StartDelete(1, world.now) == messages::Result::BUSY);
        run.service.alterBody = [](Bytes *body) {
            WriteLittleEndian<uint32_t>(*body, 0x26 + 0x14, 0);
        };
        Check("a list the format's rules refuse", run.Finish(run.second), messages::Result::SERVICE_FAILED);
        Check("leaves the inbox as it was", run.second.GetInbox().size(), messages::MAXIMUM_MESSAGES);
        run.service.alterBody = nullptr;
        run.service.status = 500;
        Check("a reply with status 500", run.List(run.second), messages::Result::SERVICE_FAILED);
        Check("is a server error", Hex(run.second.GetCode()), "0x8015000A");
        run.service.status = 200;
        run.service.extraHeaders = {"X-Err: 80155A05"};
        Check("a failure the service names in its head", run.List(run.second), messages::Result::SERVICE_FAILED);
        Check("is the request's code", Hex(run.second.GetCode()), "0x80155A05");
        run.service.extraHeaders = {"X-Delay: 60000"};
        Check("a send that is followed by a delay", run.Send(recipient, "a"), messages::Result::DONE);
        Check("the next send inside it fails", run.Send(recipient, "b"), messages::Result::THROTTLED);
        Check("a list does not", run.List(run.first), messages::Result::DONE);
    }
    {
        MessagesRun run;
        run.console.server.answer = nullptr;
        run.console.server.closeAfterReply = false;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a service that does not reply", run.List(run.first), messages::Result::REQUEST_FAILED);
        Check("ends the request with the time-out's code", Hex(run.first.GetCode()), "0x800705B4");
    }
    {
        MessagesRun run;
        run.console.world.servers.serviceRules[logon::SERVICE_MESSAGING] = simulated::ServiceRule{.result = 0x80151101};
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a sign-in the service refuses messages", run.List(run.first), messages::Result::SERVICE_UNAVAILABLE);
    }
}

}  // namespace

int main()
{
    TestRequests();
    TestTexts();
    TestReplies();
    TestMessageLife();
    TestNotices();
    TestFailures();
    std::printf("%s: done, %d passed, %d failed\n", SUITE_NAME, checks - failures, failures);
    return failures;
}
