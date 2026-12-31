// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A message service for the message client and the live API to run against on the build machine
// (tests/online_messages_host, tests/live_host): it takes the send, list, details, flags and delete requests and keeps
// each user's inbox. Its fields are the inboxes the test looks at and sets, and switches for the ways it can fail.

#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "online/byte_fields.h"
#include "online/messages/messages.h"
#include "simulated_presence.h"

namespace simulated {

// A user the service does not know, and what it answers for one.
inline constexpr uint64_t UNKNOWN_USER = 0x0009000000000999;
inline constexpr uint32_t CODE_NO_SUCH_USER = 0x80151904;

template <typename Value>
void Append(Bytes *bytes, Value value)
{
    const size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

inline void AppendBytes(Bytes *bytes, std::span<const std::byte> more)
{
    bytes->insert(bytes->end(), more.begin(), more.end());
}

// A message in a user's inbox, as the service keeps it.
struct StoredMessage {
    uint64_t sender = 0;
    uint64_t context = 0;
    uint32_t seconds = 0;  // since 2003
    uint32_t id = 0;
    uint32_t flags = 0;
    uint32_t titleId = 0;
    uint16_t minutes = 0;
    uint8_t type = 0;
    std::string gamertag;
    Bytes details;
};

inline Bytes MakeSummary(const StoredMessage &message)
{
    Bytes bytes;
    Append(&bytes, message.sender);
    Append(&bytes, message.context);
    Append(&bytes, message.seconds);
    Append(&bytes, message.id);
    Append(&bytes, message.flags);
    Append(&bytes, message.titleId);
    Append(&bytes, message.minutes);
    Append(&bytes, static_cast<uint16_t>(message.details.size()));
    Append(&bytes, message.type);
    const size_t gamertag = bytes.size();
    bytes.resize(gamertag + 15);
    std::memcpy(bytes.data() + gamertag, message.gamertag.data(), std::min<size_t>(message.gamertag.size(), 15));
    return bytes;
}

// A reply's header with the service's code after it.
inline Bytes MakeReplyHead(uint32_t type, uint32_t code)
{
    Bytes bytes(32);
    WriteLittleEndian(bytes, 0, type);
    Append(&bytes, code);
    return bytes;
}

inline Bytes MakeList(const std::vector<StoredMessage> &inbox)
{
    Bytes reply = MakeReplyHead(0x66, 0);
    Append(&reply, static_cast<uint16_t>(inbox.size()));
    for (const StoredMessage &message : inbox)
        AppendBytes(&reply, MakeSummary(message));
    return reply;
}

class MessageService {
public:
    // The reply to a request, for TunnelServer::answer.
    Bytes Answer(const SeenCall &request)
    {
        Bytes reply = AnswerMessage(request.body);
        if (alterBody)
            alterBody(&reply);
        return MakeReply(status, reply, extraHeaders);
    }

    std::map<uint64_t, std::vector<StoredMessage>> inboxes;
    uint32_t nextId = 1;
    uint32_t nextSeconds = 700'000'000;

    // Switches.
    uint32_t status = 200;
    std::vector<std::string> extraHeaders;
    std::function<void(Bytes *)> alterBody;  // changes a reply's body before it is sent

private:
    Bytes AnswerMessage(std::span<const std::byte> body)
    {
        const uint32_t type = ReadLittleEndian<uint32_t>(body, 0);
        const uint64_t user = ReadLittleEndian<uint64_t>(body, 0x20);
        std::vector<StoredMessage> &inbox = inboxes[user];
        if (type == 0x0D)
            return MakeList(inbox);
        if (type == 0x11)
            return AnswerSend(body, user);
        const uint32_t id = ReadLittleEndian<uint32_t>(body, 0x28);
        const auto message = std::ranges::find(inbox, id, &StoredMessage::id);
        const uint32_t code = message == inbox.end() ? messages::CODE_INVALID_MESSAGE_ID : 0;
        const std::map<uint32_t, uint32_t> replyTypes = {{0x0F, 0x68}, {0x10, 0x69}, {0x15, 0x6E}};
        Bytes reply = MakeReplyHead(replyTypes.at(type), code);
        if (code != 0)
            return reply;
        if (type == 0x10) {
            inbox.erase(message);
            return reply;
        }
        message->flags = (message->flags | ReadLittleEndian<uint32_t>(body, 0x2C)) & ~ReadLittleEndian<uint32_t>(body, 0x30);
        if (type == 0x0F) {
            AppendBytes(&reply, MakeSummary(*message));
            AppendBytes(&reply, message->details);
        }
        return reply;
    }

    Bytes AnswerSend(std::span<const std::byte> body, uint64_t sender)
    {
        const uint16_t count = ReadLittleEndian<uint16_t>(body, 0x3C);
        Bytes reply = MakeReplyHead(0x6A, 0);
        Append(&reply, count);
        for (size_t index = 0; index < count; index++) {
            const uint64_t recipient = ReadLittleEndian<uint64_t>(body, 0x4E + index * 8);
            Append(&reply, recipient);
            if (recipient == UNKNOWN_USER) {
                Append(&reply, CODE_NO_SUCH_USER);
                continue;
            }
            StoredMessage message;
            message.sender = sender;
            message.seconds = nextSeconds++;
            message.id = nextId++;
            message.flags = ReadLittleEndian<uint32_t>(body, 0x30);
            message.titleId = ReadLittleEndian<uint32_t>(body, 0x34);
            message.minutes = ReadLittleEndian<uint16_t>(body, 0x38);
            message.type = ReadLittleEndian<uint8_t>(body, 0x3E);
            message.gamertag = std::string(reinterpret_cast<const char *>(body.data()) + 0x3F, 15).c_str();
            const std::span<const std::byte> details = body.subspan(0x4E + count * 8U);
            message.details.assign(details.begin(), details.end());
            Append(&reply, message.id);
            inboxes[recipient].push_back(message);
        }
        return reply;
    }
};

}  // namespace simulated
