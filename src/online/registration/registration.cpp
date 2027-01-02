// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A service's sealed registration requests (online/registration/registration.h): the three plaintexts, the body
// sealed with the crypto area's AES-256-GCM, RSA-OAEP and Base64, the request's head and the reply's status.

#include "online/registration/registration.h"

#include <algorithm>
#include <cstdio>
#include <xodk/crypto/base64.hpp>
#include <xodk/crypto/rsa.hpp>

namespace xodk::online::registration {

namespace base64 = crypto::base64;
namespace cipher = crypto::cipher;
namespace rsa = crypto::rsa;

namespace {

// Appends bytes as lower-case hexadecimal to text at *length; false when text has no room.
bool AppendHex(std::span<const std::byte> bytes, std::span<char> text, size_t *length)
{
    static constexpr char DIGITS[] = "0123456789abcdef";
    if (text.size() - *length < 2 * bytes.size())
        return false;
    for (std::byte value : bytes) {
        text[(*length)++] = DIGITS[static_cast<uint8_t>(value) >> 4];
        text[(*length)++] = DIGITS[static_cast<uint8_t>(value) & 0x0F];
    }
    return true;
}

bool AppendText(std::string_view more, std::span<char> text, size_t *length)
{
    if (text.size() - *length < more.size())
        return false;
    std::copy(more.begin(), more.end(), text.begin() + static_cast<std::ptrdiff_t>(*length));
    *length += more.size();
    return true;
}

// Appends the Base64 text of bytes.
bool AppendBase64(std::span<const std::byte> bytes, std::span<char> text, size_t *length)
{
    size_t encoded = base64::GetEncodedLength(bytes.size());
    if (text.size() - *length < encoded || !base64::Encode(bytes, text.subspan(*length, encoded)))
        return false;
    *length += encoded;
    return true;
}

// True for text a request line or a header value can carry as it is.
bool IsPlainText(std::string_view text)
{
    return std::ranges::all_of(text, [](char character) {
        return character > ' ' && character < 0x7F;
    });
}

}  // namespace

// --- The plaintexts

namespace {

// Appends text as a JSON string with its quotes: a quote and a backslash behind a backslash, a control character as
// \u00XX, every other byte as it is (UTF-8 passes through).
bool AppendString(std::string_view value, std::span<char> text, size_t *length)
{
    static constexpr char DIGITS[] = "0123456789abcdef";
    if (value.size() > MAXIMUM_TEXT_BYTES || !AppendText("\"", text, length))
        return false;
    for (char character : value) {
        uint8_t byte = static_cast<uint8_t>(character);
        bool appended = false;
        if (character == '"' || character == '\\') {
            const char escaped[2] = {'\\', character};
            appended = AppendText(std::string_view(escaped, 2), text, length);
        } else if (byte < 0x20) {
            const char escaped[6] = {'\\', 'u', '0', '0', DIGITS[byte >> 4], DIGITS[byte & 0x0F]};
            appended = AppendText(std::string_view(escaped, 6), text, length);
        } else {
            appended = AppendText(std::string_view(&character, 1), text, length);
        }
        if (!appended)
            return false;
    }
    return AppendText("\"", text, length);
}

// Appends ,"name":"value" for a value that is not empty.
bool AppendMember(std::string_view name, std::string_view value, std::span<char> text, size_t *length)
{
    if (value.empty())
        return true;
    return AppendText(",\"", text, length) && AppendText(name, text, length) && AppendText("\":", text, length) && AppendString(value, text, length);
}

// Ends a plaintext: its size on success, an emptied output otherwise.
bool FinishPlaintext(bool fits, size_t length, std::span<char> output, size_t *size)
{
    if (!fits) {
        std::fill(output.begin(), output.end(), '\0');
        return false;
    }
    *size = length;
    return true;
}

}  // namespace

bool BuildConsolePlaintext(const ConsoleFacts &facts, const ConsoleProof &proof, std::span<char> output, size_t *size)
{
    *size = 0;
    size_t serialLength = static_cast<size_t>(std::find(facts.serialNumber.begin(), facts.serialNumber.end(), '\0') - facts.serialNumber.begin());
    std::string_view serial(facts.serialNumber.data(), serialLength);
    size_t length = 0;
    bool fits = AppendText("{\"serial_number\":", output, &length) && AppendString(serial, output, &length) &&
                AppendText(",\"hdd_key\":\"", output, &length) && AppendHex(facts.hardDiskKey, output, &length) &&
                AppendText("\",\"online_key\":\"", output, &length) && AppendHex(facts.onlineKey, output, &length) &&
                AppendText("\",\"mac_address\":\"", output, &length);
    for (size_t index = 0; fits && index < facts.ethernetAddress.size(); index++) {
        fits = (index == 0 || AppendText(":", output, &length)) && AppendHex(std::span(facts.ethernetAddress).subspan(index, 1), output, &length);
    }
    fits = fits && AppendText("\"", output, &length) && AppendMember("registration_key", proof.registrationKey, output, &length) &&
           AppendMember("gamertag", proof.gamertag, output, &length) && AppendMember("recovery_key", proof.recoveryKey, output, &length) &&
           AppendText("}", output, &length);
    return FinishPlaintext(fits, length, output, size);
}

bool BuildEmailPlaintext(std::string_view email, std::span<char> output, size_t *size)
{
    *size = 0;
    size_t length = 0;
    bool fits = AppendText("{\"email\":", output, &length) && AppendString(email, output, &length) && AppendText("}", output, &length);
    return FinishPlaintext(fits, length, output, size);
}

bool BuildGamertagPlaintext(std::string_view gamertag, std::span<char> output, size_t *size)
{
    *size = 0;
    size_t length = 0;
    bool fits = AppendText("{\"gamertag\":", output, &length) && AppendString(gamertag, output, &length) && AppendText("}", output, &length);
    return FinishPlaintext(fits, length, output, size);
}

// --- The sealed body

const char *DescribeSealResult(SealResult result)
{
    switch (result) {
    case SealResult::SUCCESS:
        return "success";
    case SealResult::INVALID_KEY:
        return "the service's key is not an RSA key of 2048 bits";
    case SealResult::BUFFER_TOO_SMALL:
        return "the buffer is too small";
    case SealResult::FAILED:
        return "the body could not be sealed";
    }
    return "unknown";
}

bool IsServiceKey(std::span<const std::byte> publicKey)
{
    rsa::PublicKey key;
    return key.Load(publicKey) == rsa::Result::SUCCESS && key.GetModulusBytes() == SERVICE_KEY_BYTES;
}

SealResult SealBody(std::span<const std::byte> publicKey, std::span<const std::byte> plaintext,
                    std::span<const std::byte, cipher::AES_256_KEY_BYTES> messageKey, std::span<const std::byte, cipher::GCM_NONCE_BYTES> nonce,
                    std::span<char> body, size_t *size)
{
    *size = 0;
    rsa::PublicKey key;
    if (key.Load(publicKey) != rsa::Result::SUCCESS || key.GetModulusBytes() != SERVICE_KEY_BYTES)
        return SealResult::INVALID_KEY;
    if (plaintext.size() > MAXIMUM_PLAINTEXT_BYTES)
        return SealResult::BUFFER_TOO_SMALL;
    std::array<std::byte, SERVICE_KEY_BYTES> sealedKey;
    size_t sealedKeyBytes = 0;
    if (key.EncryptOAEP(rsa::Hash::SHA256, {}, messageKey, sealedKey, &sealedKeyBytes) != rsa::Result::SUCCESS)
        return SealResult::FAILED;
    std::array<std::byte, MAXIMUM_PLAINTEXT_BYTES + cipher::GCM_TAG_BYTES> sealedBuffer;
    std::span<std::byte> sealed = std::span(sealedBuffer).first(plaintext.size() + cipher::GCM_TAG_BYTES);
    if (!cipher::SealAESGCM(messageKey, nonce, {}, plaintext, sealed))
        return SealResult::FAILED;
    size_t length = 0;
    bool fits = AppendText("{\"v\":1,\"key\":\"", body, &length) && AppendBase64(std::span(sealedKey).first(sealedKeyBytes), body, &length) &&
                AppendText("\",\"iv\":\"", body, &length) && AppendBase64(nonce, body, &length) && AppendText("\",\"data\":\"", body, &length) &&
                AppendBase64(sealed, body, &length) && AppendText("\"}", body, &length);
    if (!fits)
        return SealResult::BUFFER_TOO_SMALL;
    *size = length;
    return SealResult::SUCCESS;
}

// --- The request and the reply

bool IsRequestTarget(std::string_view host, std::string_view path)
{
    return !host.empty() && host.size() <= MAXIMUM_HOST_BYTES && IsPlainText(host) && !path.empty() && path.size() <= MAXIMUM_PATH_BYTES &&
           path.front() == '/' && IsPlainText(path);
}

bool BuildRequestHead(std::string_view host, uint16_t port, std::string_view path, size_t bodyBytes, std::span<char> output, size_t *size)
{
    *size = 0;
    if (!IsRequestTarget(host, path) || port == 0)
        return false;
    char portText[8] = "";
    if (port != 80)
        std::snprintf(portText, sizeof(portText), ":%u", static_cast<unsigned>(port));
    int written = std::snprintf(output.data(), output.size(),
                                "POST %.*s HTTP/1.1\r\n"
                                "Host: %.*s%s\r\n"
                                "Content-Type: application/json\r\n"
                                "Content-Length: %zu\r\n"
                                "Connection: close\r\n"
                                "\r\n",
                                static_cast<int>(path.size()), path.data(), static_cast<int>(host.size()), host.data(), portText, bodyBytes);
    if (written <= 0 || static_cast<size_t>(written) >= output.size())
        return false;
    *size = static_cast<size_t>(written);
    return true;
}

std::optional<uint32_t> ParseStatus(std::span<const std::byte> reply)
{
    std::string_view text(reinterpret_cast<const char *>(reply.data()), reply.size());
    size_t end = text.find('\n');
    if (end == std::string_view::npos)
        return std::nullopt;
    std::string_view line = text.substr(0, end);
    // "HTTP/1.x", a space, three digits, and then the line's end or a space.
    constexpr std::string_view PREFIX = "HTTP/1.";
    constexpr size_t STATUS_OFFSET = PREFIX.size() + 2;
    constexpr size_t STATUS_DIGITS = 3;
    if (!line.starts_with(PREFIX) || line.size() < STATUS_OFFSET + STATUS_DIGITS || line[STATUS_OFFSET - 1] != ' ')
        return std::nullopt;
    uint32_t status = 0;
    for (size_t index = 0; index < STATUS_DIGITS; index++) {
        char digit = line[STATUS_OFFSET + index];
        if (digit < '0' || digit > '9')
            return std::nullopt;
        status = status * 10 + static_cast<uint32_t>(digit - '0');
    }
    char after = line.size() > STATUS_OFFSET + STATUS_DIGITS ? line[STATUS_OFFSET + STATUS_DIGITS] : '\r';
    if (after != ' ' && after != '\r')
        return std::nullopt;
    return status;
}

}  // namespace xodk::online::registration
