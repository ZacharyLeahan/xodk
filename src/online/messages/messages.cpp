// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The message service's requests and replies (online/messages/messages.h). Every field is little-endian and none is
// aligned. Nothing of a reply is taken before its length was checked against what it says it holds.

#include "online/messages/messages.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::messages {

namespace {

using presence::MESSAGE_HEADER_BYTES;

// --- Request and reply types

constexpr uint32_t LIST_REQUEST = 0x0D;
constexpr uint32_t DETAILS_REQUEST = 0x0F;
constexpr uint32_t DELETE_REQUEST = 0x10;
constexpr uint32_t SEND_REQUEST = 0x11;
constexpr uint32_t SET_FLAGS_REQUEST = 0x15;
constexpr uint32_t LIST_REPLY = 0x66;
constexpr uint32_t DETAILS_REPLY = 0x68;
constexpr uint32_t DELETE_REPLY = 0x69;
constexpr uint32_t SEND_REPLY = 0x6A;
constexpr uint32_t SET_FLAGS_REPLY = 0x6E;

// --- Offsets

// Every request but a send: the user, the message, then what the request is about it.
constexpr size_t USER_OFFSET = 0x20;
constexpr size_t MESSAGE_OFFSET = 0x28;
constexpr size_t SET_FLAGS_OFFSET = 0x2C;

constexpr size_t SEND_CONTEXT_OFFSET = 0x28;
constexpr size_t SEND_FLAGS_OFFSET = 0x30;
constexpr size_t SEND_TITLE_OFFSET = 0x34;
constexpr size_t SEND_MINUTES_OFFSET = 0x38;
constexpr size_t SEND_DETAILS_BYTES_OFFSET = 0x3A;
constexpr size_t SEND_RECIPIENT_COUNT_OFFSET = 0x3C;
constexpr size_t SEND_TYPE_OFFSET = 0x3E;
constexpr size_t SEND_GAMERTAG_OFFSET = 0x3F;

// Every reply: the service's code after the header; a list's and a send's count and entries after that.
constexpr size_t REPLY_CODE_OFFSET = 0x20;
constexpr size_t REPLY_COUNT_OFFSET = 0x24;
constexpr size_t REPLY_ENTRIES_OFFSET = 0x26;
constexpr size_t SHORT_REPLY_BYTES = 0x24;
constexpr size_t DETAILS_SUMMARY_OFFSET = 0x24;
constexpr size_t DETAILS_BLOCK_OFFSET = 0x58;

constexpr size_t SUMMARY_BYTES = 0x34;
constexpr size_t SEND_RESULT_BYTES = 12;

// --- Rules of a summary

constexpr uint8_t TYPE_TEAM_RECRUIT = 4;
constexpr uint8_t TYPE_COMPETITION_REMINDER = 5;
constexpr uint8_t TYPE_COMPETITION_REQUEST = 6;
constexpr uint32_t FLAG_TEAM_CONTEXT = 0x40;
constexpr uint32_t FLAG_COMPETITION_CONTEXT = 0x80;
constexpr uint32_t PRIVATE_FLAG = 0x00200000;
constexpr size_t LEAST_DETAILS_BYTES = 4;

// --- Times

constexpr uint64_t TICKS_IN_SECOND = 10'000'000;
// A message's sent time counts seconds from 1 January 2003.
constexpr uint64_t SECONDS_FROM_1601_TO_2003 = 12'685'852'800;

// --- Properties

// Each is described by its id, its type and a 16-bit word: a small value itself, or where its value starts in the area
// after the descriptors.
constexpr size_t DETAILS_HEAD_BYTES = 4;
constexpr size_t DESCRIPTOR_BYTES = 4;
constexpr uint8_t TEXT_ID = 0xC4;
constexpr uint8_t LANGUAGE_ID = 0xC5;
constexpr uint8_t INTEGER_TYPE = 4;
constexpr uint8_t STRING_TYPE = 6;

// The header and the user, which every request but a send begins with, and the message for those about one.
size_t StartRequest(const RequestHead &head, uint32_t type, size_t size, uint64_t user, uint32_t message, std::span<std::byte> output)
{
    if (output.size() < size)
        return 0;
    std::ranges::fill(output.first(size), std::byte{0});
    presence::WriteMessageHeader({type, static_cast<uint32_t>(size - MESSAGE_HEADER_BYTES), head.number, head.identification}, output);
    WriteLittleEndian(output, USER_OFFSET, user);
    if (size >= MESSAGE_OFFSET + sizeof(message))
        WriteLittleEndian(output, MESSAGE_OFFSET, message);
    return size;
}

// 0 for a reply of the type with at least leastBytes in which the service names no failure.
uint32_t CheckReply(std::span<const std::byte> reply, uint32_t type, size_t leastBytes)
{
    if (reply.size() < leastBytes || ReadLittleEndian<uint32_t>(reply, 0) != type)
        return CODE_SERVER_ERROR;
    uint32_t code = ReadLittleEndian<uint32_t>(reply, REPLY_CODE_OFFSET);
    return IsFailureCode(code) ? code : 0;
}

// Reads the summary at the start of bytes, which hold one; false when it breaks a rule of the format.
bool ReadSummary(std::span<const std::byte> bytes, Summary *summary)
{
    constexpr size_t CONTEXT = 0x08;
    constexpr size_t SENT = 0x10;
    constexpr size_t ID = 0x14;
    constexpr size_t FLAGS = 0x18;
    constexpr size_t TITLE = 0x1C;
    constexpr size_t MINUTES = 0x20;
    constexpr size_t DETAILS = 0x22;
    constexpr size_t TYPE = 0x24;
    constexpr size_t GAMERTAG = 0x25;
    *summary = Summary{};
    summary->sender = ReadLittleEndian<uint64_t>(bytes, 0);
    summary->context = ReadLittleEndian<uint64_t>(bytes, CONTEXT);
    summary->sentTime = (ReadLittleEndian<uint32_t>(bytes, SENT) + SECONDS_FROM_1601_TO_2003) * TICKS_IN_SECOND;
    summary->id = ReadLittleEndian<uint32_t>(bytes, ID);
    summary->flags = ReadLittleEndian<uint32_t>(bytes, FLAGS) & ~PRIVATE_FLAG;
    summary->titleId = ReadLittleEndian<uint32_t>(bytes, TITLE);
    summary->minutesToExpiry = ReadLittleEndian<uint16_t>(bytes, MINUTES);
    summary->detailsBytes = ReadLittleEndian<uint16_t>(bytes, DETAILS);
    summary->type = ReadLittleEndian<uint8_t>(bytes, TYPE);
    std::memcpy(summary->gamertag.data(), bytes.data() + GAMERTAG, GAMERTAG_BYTES);
    const bool ofTeam = (summary->flags & FLAG_TEAM_CONTEXT) != 0;
    const bool ofCompetition = (summary->flags & FLAG_COMPETITION_CONTEXT) != 0;
    if (summary->id == 0 || IsFailureCode(summary->id) || (ofTeam && ofCompetition))
        return false;
    if ((ofTeam || ofCompetition) && summary->context == 0)
        return false;
    if (summary->type == TYPE_TEAM_RECRUIT && !ofTeam)
        return false;
    if ((summary->type == TYPE_COMPETITION_REMINDER || summary->type == TYPE_COMPETITION_REQUEST) && !ofCompetition)
        return false;
    return summary->detailsBytes == 0 || (summary->detailsBytes >= LEAST_DETAILS_BYTES && summary->detailsBytes <= MAXIMUM_DETAILS_BYTES);
}

}  // namespace

bool IsExpired(const Summary &summary, uint64_t now)
{
    return summary.sentTime + summary.minutesToExpiry * 60ULL * TICKS_IN_SECOND < now;
}

// --- A message's text

std::optional<size_t> CountTextUnits(std::string_view text)
{
    // The first character that needs each length of UTF-8: one written longer than it needs is refused.
    constexpr std::array<uint32_t, 5> SMALLEST{0, 0, 0x80, 0x800, 0x10000};
    size_t units = 0;
    size_t place = 0;
    while (place < text.size()) {
        const uint8_t first = static_cast<uint8_t>(text[place]);
        const size_t length = first < 0x80 ? 1 : (first & 0xE0) == 0xC0 ? 2 : (first & 0xF0) == 0xE0 ? 3 : (first & 0xF8) == 0xF0 ? 4 : 0;
        if (first == 0 || length == 0 || place + length > text.size())
            return std::nullopt;
        uint32_t character = length == 1 ? first : first & (0x7Fu >> length);
        for (size_t index = 1; index < length; index++) {
            const uint8_t next = static_cast<uint8_t>(text[place + index]);
            if ((next & 0xC0) != 0x80)
                return std::nullopt;
            character = character << 6 | (next & 0x3Fu);
        }
        const bool isSurrogate = character >= 0xD800 && character <= 0xDFFF;
        if (character < SMALLEST[length] || character > 0x10FFFF || isSurrogate)
            return std::nullopt;
        units += length == 4 ? 2 : 1;
        place += length;
    }
    return units;
}

size_t BuildTextDetails(std::string_view text, uint32_t language, std::span<std::byte> output)
{
    constexpr uint16_t PROPERTY_COUNT = 2;
    constexpr size_t AREA_OFFSET = DETAILS_HEAD_BYTES + PROPERTY_COUNT * DESCRIPTOR_BYTES;
    const size_t stringBytes = text.size() + 1;
    const size_t languageOffset = sizeof(uint16_t) + stringBytes;
    const size_t areaBytes = languageOffset + sizeof(language);
    if (AREA_OFFSET + areaBytes > std::min(output.size(), MAXIMUM_DETAILS_BYTES))
        return 0;
    WriteLittleEndian(output, 0, PROPERTY_COUNT);
    WriteLittleEndian(output, 2, static_cast<uint16_t>(areaBytes));
    WriteLittleEndian(output, 4, TEXT_ID);
    WriteLittleEndian(output, 5, STRING_TYPE);
    WriteLittleEndian<uint16_t>(output, 6, 0);
    WriteLittleEndian(output, 8, LANGUAGE_ID);
    WriteLittleEndian(output, 9, INTEGER_TYPE);
    WriteLittleEndian(output, 10, static_cast<uint16_t>(languageOffset));
    std::span<std::byte> area = output.subspan(AREA_OFFSET, areaBytes);
    WriteLittleEndian(area, 0, static_cast<uint16_t>(stringBytes));
    std::memcpy(area.data() + sizeof(uint16_t), text.data(), text.size());
    area[languageOffset - 1] = std::byte{0};
    WriteLittleEndian(area, languageOffset, language);
    return AREA_OFFSET + areaBytes;
}

std::optional<std::string_view> FindText(std::span<const std::byte> details)
{
    if (details.size() < DETAILS_HEAD_BYTES)
        return std::nullopt;
    const size_t count = ReadLittleEndian<uint16_t>(details, 0);
    const size_t areaOffset = DETAILS_HEAD_BYTES + count * DESCRIPTOR_BYTES;
    if (areaOffset > details.size() || ReadLittleEndian<uint16_t>(details, 2) != details.size() - areaOffset)
        return std::nullopt;
    const std::span<const std::byte> area = details.subspan(areaOffset);
    for (size_t index = 0; index < count; index++) {
        const size_t descriptor = DETAILS_HEAD_BYTES + index * DESCRIPTOR_BYTES;
        const uint8_t id = ReadLittleEndian<uint8_t>(details, descriptor);
        const uint8_t type = ReadLittleEndian<uint8_t>(details, descriptor + 1);
        if (id != TEXT_ID || type != STRING_TYPE)
            continue;
        const size_t offset = ReadLittleEndian<uint16_t>(details, descriptor + 2);
        if (offset + sizeof(uint16_t) > area.size())
            return std::nullopt;
        const size_t bytes = ReadLittleEndian<uint16_t>(area, offset);
        const size_t start = offset + sizeof(uint16_t);
        if (bytes == 0 || start + bytes > area.size() || area[start + bytes - 1] != std::byte{0})
            return std::nullopt;
        return std::string_view(reinterpret_cast<const char *>(area.data()) + start, bytes - 1);
    }
    return std::nullopt;
}

// --- Requests

size_t BuildListRequest(const RequestHead &head, uint64_t user, std::span<std::byte> output)
{
    return StartRequest(head, LIST_REQUEST, LIST_REQUEST_BYTES, user, 0, output);
}

size_t BuildSendRequest(const RequestHead &head, const SendRequest &request, std::span<std::byte> output)
{
    const size_t detailsOffset = SEND_REQUEST_FIXED_BYTES + request.recipients.size() * sizeof(uint64_t);
    const size_t size = StartRequest(head, SEND_REQUEST, detailsOffset + request.details.size(), request.sender, 0, output);
    if (size == 0)
        return 0;
    WriteLittleEndian<uint64_t>(output, SEND_CONTEXT_OFFSET, 0);
    WriteLittleEndian(output, SEND_FLAGS_OFFSET, request.flags);
    WriteLittleEndian(output, SEND_TITLE_OFFSET, request.titleId);
    WriteLittleEndian(output, SEND_MINUTES_OFFSET, request.minutesToExpiry);
    WriteLittleEndian(output, SEND_DETAILS_BYTES_OFFSET, static_cast<uint16_t>(request.details.size()));
    WriteLittleEndian(output, SEND_RECIPIENT_COUNT_OFFSET, static_cast<uint16_t>(request.recipients.size()));
    WriteLittleEndian(output, SEND_TYPE_OFFSET, request.type);
    std::memcpy(output.data() + SEND_GAMERTAG_OFFSET, request.gamertag.data(), std::min(GetTextLength(request.gamertag), GAMERTAG_BYTES));
    for (size_t index = 0; index < request.recipients.size(); index++)
        WriteLittleEndian(output, SEND_REQUEST_FIXED_BYTES + index * sizeof(uint64_t), request.recipients[index]);
    std::ranges::copy(request.details, output.begin() + static_cast<ptrdiff_t>(detailsOffset));
    return size;
}

size_t BuildDetailsRequest(const RequestHead &head, uint64_t user, uint32_t message, std::span<std::byte> output)
{
    return StartRequest(head, DETAILS_REQUEST, MESSAGE_REQUEST_BYTES, user, message, output);
}

size_t BuildSetFlagsRequest(const RequestHead &head, uint64_t user, uint32_t message, uint32_t flags, std::span<std::byte> output)
{
    const size_t size = StartRequest(head, SET_FLAGS_REQUEST, MESSAGE_REQUEST_BYTES, user, message, output);
    if (size != 0)
        WriteLittleEndian(output, SET_FLAGS_OFFSET, flags);
    return size;
}

size_t BuildDeleteRequest(const RequestHead &head, uint64_t user, uint32_t message, std::span<std::byte> output)
{
    return StartRequest(head, DELETE_REQUEST, DELETE_REQUEST_BYTES, user, message, output);
}

// --- Replies

uint32_t ReadListReply(std::span<const std::byte> reply, std::span<Summary> summaries, size_t *count)
{
    if (uint32_t code = CheckReply(reply, LIST_REPLY, REPLY_ENTRIES_OFFSET); code != 0)
        return code;
    const size_t listed = ReadLittleEndian<uint16_t>(reply, REPLY_COUNT_OFFSET);
    if (REPLY_ENTRIES_OFFSET + listed * SUMMARY_BYTES > reply.size())
        return CODE_SERVER_ERROR;
    const auto read = [reply](size_t index, Summary *summary) {
        return ReadSummary(reply.subspan(REPLY_ENTRIES_OFFSET + index * SUMMARY_BYTES, SUMMARY_BYTES), summary);
    };
    // Every summary is checked before the first one is taken: a refused list changes nothing.
    Summary checked;
    for (size_t index = 0; index < listed; index++) {
        if (!read(index, &checked))
            return CODE_SERVER_ERROR;
    }
    *count = std::min(listed, summaries.size());
    for (size_t index = 0; index < *count; index++)
        static_cast<void>(read(index, &summaries[index]));
    return 0;
}

uint32_t ReadDetailsReply(std::span<const std::byte> reply, Summary *summary, std::span<const std::byte> *details)
{
    if (uint32_t code = CheckReply(reply, DETAILS_REPLY, DETAILS_BLOCK_OFFSET); code != 0)
        return code;
    if (!ReadSummary(reply.subspan(DETAILS_SUMMARY_OFFSET, SUMMARY_BYTES), summary) || DETAILS_BLOCK_OFFSET + summary->detailsBytes > reply.size())
        return CODE_SERVER_ERROR;
    *details = reply.subspan(DETAILS_BLOCK_OFFSET, summary->detailsBytes);
    return 0;
}

uint32_t ReadSendReply(std::span<const std::byte> reply)
{
    if (uint32_t code = CheckReply(reply, SEND_REPLY, REPLY_ENTRIES_OFFSET); code != 0)
        return code;
    const size_t count = ReadLittleEndian<uint16_t>(reply, REPLY_COUNT_OFFSET);
    if (count == 0 || REPLY_ENTRIES_OFFSET + count * SEND_RESULT_BYTES > reply.size())
        return CODE_SERVER_ERROR;
    // A result is a failure's code or the number the message was given, which is never 0.
    for (size_t index = 0; index < count; index++) {
        if (ReadLittleEndian<uint32_t>(reply, REPLY_ENTRIES_OFFSET + index * SEND_RESULT_BYTES + sizeof(uint64_t)) == 0)
            return CODE_SERVER_ERROR;
    }
    return 0;
}

uint32_t FindSendResult(std::span<const std::byte> reply, uint64_t recipient)
{
    const size_t count = ReadLittleEndian<uint16_t>(reply, REPLY_COUNT_OFFSET);
    for (size_t index = 0; index < count; index++) {
        const size_t entry = REPLY_ENTRIES_OFFSET + index * SEND_RESULT_BYTES;
        if (ReadLittleEndian<uint64_t>(reply, entry) != recipient)
            continue;
        const uint32_t value = ReadLittleEndian<uint32_t>(reply, entry + sizeof(uint64_t));
        return IsFailureCode(value) ? value : 0;
    }
    return CODE_FAILED;
}

uint32_t ReadSetFlagsReply(std::span<const std::byte> reply)
{
    return CheckReply(reply, SET_FLAGS_REPLY, SHORT_REPLY_BYTES);
}

uint32_t ReadDeleteReply(std::span<const std::byte> reply)
{
    return CheckReply(reply, DELETE_REPLY, SHORT_REPLY_BYTES);
}

}  // namespace xodk::online::messages
