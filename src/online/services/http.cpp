// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The HTTP of a request to an online service (online/services/services.h; RFC 9110, RFC 9112): a POST in HTTP/1.0
// whose user agent and content type name the service by its id in hexadecimal, with no Host header, and a reply whose
// status line and four headers are read (Content-Length and the service's own X-Err, X-Delay and X-DelayFlags).

#include "online/services/services.h"

#include <algorithm>
#include <cstdio>
#include <optional>

namespace xodk::online::services {

namespace {

constexpr std::string_view HTTP_VERSION_PREFIX = "HTTP/";
constexpr size_t STATUS_DIGITS = 3;

std::string_view TrimSpaces(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    return text;
}

char ToLowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

// True when name is the header name wanted, which is in lower case.
bool IsHeaderName(std::string_view name, std::string_view wanted)
{
    return std::ranges::equal(name, wanted, [](char first, char second) {
        return ToLowerCase(first) == second;
    });
}

// The value of a run of digits in this base that fits 64 bits without overflow; empty for anything else.
std::optional<uint64_t> ParseNumber(std::string_view text, uint32_t base)
{
    if (text.empty() || text.size() > 16)
        return std::nullopt;
    uint64_t value = 0;
    for (char character : text) {
        uint32_t digit = 0;
        char lower = ToLowerCase(character);
        if (lower >= '0' && lower <= '9')
            digit = static_cast<uint32_t>(lower - '0');
        else if (lower >= 'a' && lower <= 'f')
            digit = static_cast<uint32_t>(lower - 'a' + 10);
        else
            return std::nullopt;
        if (digit >= base)
            return std::nullopt;
        value = value * base + digit;
    }
    return value;
}

// The value of the decimal digits text starts with, after an optional sign: 0 without digits, empty for a negative
// value, and a value past 32 bits reads as the largest.
std::optional<uint32_t> ParseLeadingDecimal(std::string_view text)
{
    bool negative = !text.empty() && text.front() == '-';
    if (!text.empty() && (text.front() == '-' || text.front() == '+'))
        text.remove_prefix(1);
    uint64_t value = 0;
    for (char character : text) {
        if (character < '0' || character > '9')
            break;
        value = std::min<uint64_t>(value * 10 + static_cast<uint64_t>(character - '0'), UINT32_MAX);
    }
    if (negative && value != 0)
        return std::nullopt;
    return static_cast<uint32_t>(value);
}

// The status of a status line ("HTTP/1.0 200 OK"); empty when the line is none.
std::optional<uint32_t> ParseStatusLine(std::string_view line)
{
    if (!line.starts_with(HTTP_VERSION_PREFIX))
        return std::nullopt;
    size_t space = line.find(' ');
    if (space == std::string_view::npos)
        return std::nullopt;
    std::string_view rest = TrimSpaces(line.substr(space));
    if (rest.size() < STATUS_DIGITS || (rest.size() > STATUS_DIGITS && rest[STATUS_DIGITS] != ' '))
        return std::nullopt;
    std::optional<uint64_t> status = ParseNumber(rest.substr(0, STATUS_DIGITS), 10);
    if (!status.has_value())
        return std::nullopt;
    return static_cast<uint32_t>(*status);
}

// A line without the spaces and tabs it starts with.
std::string_view SkipBlanks(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    return text;
}

// True when line starts with the header's name and its colon, the colon directly after the name; wanted is the name
// with the colon, in lower case.
bool StartsWithHeader(std::string_view line, std::string_view wanted)
{
    return line.size() >= wanted.size() && IsHeaderName(line.substr(0, wanted.size()), wanted);
}

// The value of a line that is all hexadecimal digits, 1 to 16 of them, its low 32 bits; 0 for an empty line; none
// for any other: a prefix, a sign, a blank or any text among or after the digits, or more than 16 digits.
std::optional<uint32_t> ParseServiceNumber(std::string_view text)
{
    if (text.empty())
        return 0;
    std::optional<uint64_t> value = ParseNumber(text, 16);
    if (!value.has_value())
        return std::nullopt;
    return static_cast<uint32_t>(*value);
}

// A failure code a service wrote in decimal: text that is decimal digits alone and whose value is a 32-bit failure
// code, 0x80000000 to 0xFFFFFFFF (ten digits, 2147483648 to 4294967295); none for any other text.
std::optional<uint32_t> ParseDecimalFailureCode(std::string_view text)
{
    constexpr uint64_t FIRST_FAILURE_CODE = 0x80000000;
    std::optional<uint64_t> value = ParseNumber(text, 10);
    if (!value.has_value() || *value < FIRST_FAILURE_CODE || *value > UINT32_MAX)
        return std::nullopt;
    return static_cast<uint32_t>(*value);
}

// The X-Err line as the service's own client library reads it: the value starts after the first space of the line
// and the blanks that follow it, runs to the line's end, and is hexadecimal digits alone. A line without a space has
// an empty value, which reads as 0 like a value of zeros. Each X-Err line replaces the one before it. Where the value
// cannot be read, that library goes on with a number the service never sent; here the reply counts as a failure
// with CODE_REPLY_NOT_UNDERSTOOD, so that a refusal a service spells in its own way never passes for success.
//
// One spelling of a service's own is read beside the library's: a failure code in decimal ("2148864009" for
// 0x80151009). It is taken only when the hexadecimal reading cannot be a 32-bit failure code (it does not fit 32 bits,
// or its top bit is clear) and the text is decimal digits alone whose value is one. A value that is a failure code in
// hexadecimal keeps that meaning ("80151009"), and so does everything a decimal failure code cannot be: 0, a small
// number, a success value, 17 digits.
void TakeServiceCode(std::string_view line, ReplyHead *head)
{
    size_t space = line.find(' ');
    std::string_view value = space == std::string_view::npos ? std::string_view() : SkipBlanks(line.substr(space));
    std::optional<uint64_t> whole = value.empty() ? std::optional<uint64_t>(0) : ParseNumber(value, 16);
    std::optional<uint32_t> code = ParseServiceNumber(value);
    bool isHexadecimalFailure = whole.has_value() && *whole <= UINT32_MAX && (*whole & 0x80000000) != 0;
    std::optional<uint32_t> decimal = isHexadecimalFailure ? std::nullopt : ParseDecimalFailureCode(value);
    head->hasServiceCode = true;
    head->isServiceCodeDecimal = decimal.has_value();
    if (decimal.has_value())
        code = decimal;
    head->isServiceCodeUnreadable = !code.has_value();
    head->serviceCode = code.value_or(CODE_REPLY_NOT_UNDERSTOOD);
}

// Takes one header line into head. The service's three headers count only with the colon directly after the name.
// False for a Content-Length that is no number: the body's end would be unknown.
bool TakeHeader(std::string_view line, ReplyHead *head)
{
    line = SkipBlanks(line);
    if (StartsWithHeader(line, "x-err:")) {
        TakeServiceCode(line, head);
        return true;
    }
    if (StartsWithHeader(line, "x-delay:")) {
        // A signed decimal number after any blanks; what follows its digits is not looked at.
        std::optional<uint32_t> delay = ParseLeadingDecimal(SkipBlanks(line.substr(std::string_view("x-delay:").size())));
        if (delay.has_value() && *delay <= MAXIMUM_DELAY_MILLISECONDS) {
            head->hasDelay = true;
            head->delayMilliseconds = *delay;
        }
        return true;
    }
    if (StartsWithHeader(line, "x-delayflags:")) {
        // Read as an X-Err value is, from behind the colon and its blanks; a value that cannot be read sets nothing.
        std::optional<uint32_t> flags = ParseServiceNumber(SkipBlanks(line.substr(std::string_view("x-delayflags:").size())));
        if (flags.has_value() && (*flags & ~THROTTLE_FLAGS_MASK) != 0) {
            head->hasDelayFlags = true;
            head->delayFlags = *flags;
        }
        return true;
    }
    size_t colon = line.find(':');
    if (colon == std::string_view::npos)
        return true;
    if (IsHeaderName(TrimSpaces(line.substr(0, colon)), "content-length")) {
        std::optional<uint64_t> length = ParseNumber(TrimSpaces(line.substr(colon + 1)), 10);
        if (!length.has_value() || *length > SIZE_MAX)
            return false;
        head->hasContentLength = true;
        head->contentLength = static_cast<size_t>(*length);
    }
    return true;
}

}  // namespace

bool BuildRequestHead(uint32_t serviceId, std::string_view path, size_t contentBytes, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    bool printable = std::ranges::all_of(path, [](char character) {
        return character > ' ' && character < 0x7F;
    });
    if (path.empty() || path.size() > MAXIMUM_PATH_BYTES || !printable)
        return false;
    std::array<char, MAXIMUM_REQUEST_HEAD_BYTES + 1> text;
    int written = std::snprintf(text.data(), text.size(),
                                "POST %.*s HTTP/1.0\r\n"
                                "User-Agent: %x/%s\r\n"
                                "Content-type: xon/%x\r\n"
                                "Content-Length: %zu\r\n"
                                "\r\n",
                                static_cast<int>(path.size()), path.data(), static_cast<unsigned>(serviceId), CLIENT_VERSION,
                                static_cast<unsigned>(serviceId), contentBytes);
    if (written <= 0 || static_cast<size_t>(written) >= text.size() || static_cast<size_t>(written) > output.size())
        return false;
    std::transform(text.begin(), text.begin() + written, output.begin(), [](char character) {
        return static_cast<std::byte>(character);
    });
    *size = static_cast<size_t>(written);
    return true;
}

// A line ends at its line feed; the carriage return before it is not part of the line (RFC 9112 section 2.2 lets a
// reader take a line feed alone).
HeadState ParseReplyHead(std::span<const std::byte> bytes, ReplyHead *head)
{
    *head = ReplyHead{};
    std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    size_t position = 0;
    bool first = true;
    for (;;) {
        size_t end = text.find('\n', position);
        if (end == std::string_view::npos) {
            // Without its end, a first line long enough to show that it is no status line is refused at once.
            bool statusLike = text.size() < HTTP_VERSION_PREFIX.size() || text.starts_with(HTTP_VERSION_PREFIX);
            return first && !statusLike ? HeadState::MALFORMED : HeadState::INCOMPLETE;
        }
        std::string_view line = text.substr(position, end - position);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        position = end + 1;
        if (first) {
            std::optional<uint32_t> status = ParseStatusLine(line);
            if (!status.has_value())
                return HeadState::MALFORMED;
            head->status = *status;
            first = false;
            continue;
        }
        if (line.empty()) {
            head->headBytes = position;
            return HeadState::COMPLETE;
        }
        if (!TakeHeader(line, head))
            return HeadState::MALFORMED;
    }
}

}  // namespace xodk::online::services
