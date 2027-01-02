// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The accounts service's messages (online/accounts/accounts.h): the bodies of a creation, a recovery, a gamertag
// reservation and a voucher check, written field by field, the replies read with every length checked against the
// bytes that came, and the stored record a reply becomes.

#include "online/accounts/accounts.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace xodk::online::accounts {

namespace {

// --- Counted strings

constexpr size_t COUNT_BYTES = 2;

// A string and the most characters its field takes.
struct BoundedString {
    std::string_view text;
    size_t maximumCharacters;
};

// The UTF-16 code units a UTF-8 text converts to: one for each character, two for one outside the basic plane, whose
// UTF-8 form starts with a byte of 0xF0 or above. A continuation byte counts nothing.
size_t CountCharacters(std::string_view text)
{
    size_t count = 0;
    for (char character : text) {
        uint8_t byte = static_cast<uint8_t>(character);
        if ((byte & 0xC0) == 0x80)
            continue;
        count += byte >= 0xF0 ? 2 : 1;
    }
    return count;
}

// Writes body's strings after its first fixedBytes, each as its count of bytes and its bytes.
BuildResult WriteStrings(std::span<const BoundedString> strings, size_t fixedBytes, std::span<std::byte> output, size_t *size)
{
    size_t total = fixedBytes;
    for (const BoundedString &string : strings) {
        if (CountCharacters(string.text) > string.maximumCharacters || string.text.size() > UINT16_MAX)
            return BuildResult::STRING_TOO_LONG;
        total += COUNT_BYTES + string.text.size();
    }
    if (total > output.size())
        return BuildResult::BUFFER_TOO_SMALL;
    size_t offset = fixedBytes;
    for (const BoundedString &string : strings) {
        WriteLittleEndian<uint16_t>(output, offset, static_cast<uint16_t>(string.text.size()));
        offset += COUNT_BYTES;
        if (!string.text.empty())
            std::memcpy(output.data() + offset, string.text.data(), string.text.size());
        offset += string.text.size();
    }
    *size = total;
    return BuildResult::SUCCESS;
}

// --- Layouts

// A creation request's fixed part.
constexpr size_t CREATION_MACHINE_ID_OFFSET = 0x00;
constexpr size_t CREATION_TITLE_ID_OFFSET = 0x08;
constexpr size_t CREATION_BIRTH_DATE_OFFSET = 0x0C;
constexpr size_t CREATION_OPERATOR_OFFERS_OFFSET = 0x14;
constexpr size_t CREATION_PARTNER_OFFERS_OFFSET = 0x15;
constexpr size_t CREATION_COUNTRY_OFFSET = 0x16;
constexpr size_t CREATION_LANGUAGE_OFFSET = 0x17;
constexpr size_t CREATION_CARD_TYPE_OFFSET = 0x19;
constexpr size_t CREATION_CARD_EXPIRY_OFFSET = 0x1A;

// A reservation's fixed part.
constexpr size_t RESERVATION_COUNTRY_OFFSET = 8;
constexpr size_t RESERVATION_MAXIMUM_NAMES_OFFSET = 9;

// The reply to a creation and a recovery.
constexpr size_t REPLY_USER_ID_OFFSET = 0x00;
constexpr size_t REPLY_KEY_OFFSET = 0x08;
constexpr size_t REPLY_DOMAIN_OFFSET = 0x18;
constexpr size_t REPLY_REALM_OFFSET = 0x2C;
static_assert(REPLY_REALM_OFFSET + keys::REALM_BYTES == ACCOUNT_REPLY_BYTES);

// What a reservation's reply may spend on each name, beside its count.
constexpr size_t RESERVATION_REPLY_BYTES_PER_NAME = 20;

// The moment the stamps of user records count from, as a FILETIME, and one step of the count.
constexpr uint64_t STAMP_BASE_TIME = 0x01BF5C72FEFB6A60;
constexpr uint64_t STAMP_STEP = 20'000'000;

}  // namespace

// --- Requests

const char *DescribeBuildResult(BuildResult result)
{
    switch (result) {
    case BuildResult::SUCCESS:
        return "success";
    case BuildResult::STRING_TOO_LONG:
        return "a string is longer than its field";
    case BuildResult::BUFFER_TOO_SMALL:
        return "the buffer is too small";
    }
    return "unknown";
}

BuildResult BuildCreationRequest(const CreationRequest &request, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < CREATION_FIXED_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    const std::array<BoundedString, CREATION_STRING_COUNT> strings = {{
        {request.gamertag, MAXIMUM_GAMERTAG_CHARACTERS},
        {request.firstName, MAXIMUM_NAME_CHARACTERS},
        {request.lastName, MAXIMUM_NAME_CHARACTERS},
        {request.street1, MAXIMUM_STREET_CHARACTERS},
        {request.street2, MAXIMUM_STREET_CHARACTERS},
        {request.district, MAXIMUM_STREET_CHARACTERS},
        {request.city, MAXIMUM_CITY_CHARACTERS},
        {request.state, MAXIMUM_CITY_CHARACTERS},
        {request.postalCode, MAXIMUM_POSTAL_CODE_CHARACTERS},
        {request.telephonePrefix, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.telephoneNumber, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.telephoneExtension, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.cardHolder, MAXIMUM_NAME_CHARACTERS},
        {request.cardNumber, MAXIMUM_CARD_NUMBER_CHARACTERS},
        {request.email, MAXIMUM_EMAIL_CHARACTERS},
        {request.bankCode, MAXIMUM_BANK_CHARACTERS},
        {request.branchCode, MAXIMUM_BANK_CHARACTERS},
        {request.checkDigits, MAXIMUM_BANK_CHARACTERS},
        {request.voucher, MAXIMUM_VOUCHER_CHARACTERS},
    }};
    BuildResult written = WriteStrings(strings, CREATION_FIXED_BYTES, output, size);
    if (written != BuildResult::SUCCESS)
        return written;
    WriteLittleEndian<uint64_t>(output, CREATION_MACHINE_ID_OFFSET, request.machineId);
    // The request names no title.
    WriteLittleEndian<uint32_t>(output, CREATION_TITLE_ID_OFFSET, 0);
    WriteLittleEndian<uint64_t>(output, CREATION_BIRTH_DATE_OFFSET, request.birthDate);
    output[CREATION_OPERATOR_OFFERS_OFFSET] = std::byte{static_cast<uint8_t>(request.operatorOffers ? 1 : 0)};
    output[CREATION_PARTNER_OFFERS_OFFSET] = std::byte{static_cast<uint8_t>(request.partnerOffers ? 1 : 0)};
    output[CREATION_COUNTRY_OFFSET] = std::byte{request.countryId};
    WriteLittleEndian<uint16_t>(output, CREATION_LANGUAGE_OFFSET, request.languageId);
    output[CREATION_CARD_TYPE_OFFSET] = std::byte{request.cardTypeId};
    WriteLittleEndian<uint64_t>(output, CREATION_CARD_EXPIRY_OFFSET, request.cardExpiry);
    return BuildResult::SUCCESS;
}

BuildResult BuildRecoveryRequest(const RecoveryRequest &request, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < RECOVERY_FIXED_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    const std::array<BoundedString, RECOVERY_STRING_COUNT> strings = {{
        {request.gamertag, MAXIMUM_GAMERTAG_CHARACTERS},
        {request.telephonePrefix, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.telephoneNumber, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.telephoneExtension, MAXIMUM_TELEPHONE_CHARACTERS},
        {request.postalCode, MAXIMUM_POSTAL_CODE_CHARACTERS},
        {request.cardHolder, MAXIMUM_NAME_CHARACTERS},
        {request.cardNumber, MAXIMUM_CARD_NUMBER_CHARACTERS},
    }};
    BuildResult written = WriteStrings(strings, RECOVERY_FIXED_BYTES, output, size);
    if (written != BuildResult::SUCCESS)
        return written;
    WriteLittleEndian<uint64_t>(output, 0, request.machineId);
    return BuildResult::SUCCESS;
}

BuildResult BuildReservationRequest(const ReservationRequest &request, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < RESERVATION_FIXED_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    const std::array<BoundedString, 1> strings = {{{request.gamertag, MAXIMUM_GAMERTAG_CHARACTERS}}};
    BuildResult written = WriteStrings(strings, RESERVATION_FIXED_BYTES, output, size);
    if (written != BuildResult::SUCCESS)
        return written;
    WriteLittleEndian<uint64_t>(output, 0, request.machineId);
    output[RESERVATION_COUNTRY_OFFSET] = std::byte{request.countryId};
    WriteLittleEndian<uint16_t>(output, RESERVATION_MAXIMUM_NAMES_OFFSET, request.maximumNames);
    return BuildResult::SUCCESS;
}

BuildResult BuildVoucherCheckRequest(uint8_t countryId, std::string_view voucher, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (voucher.size() > MAXIMUM_VOUCHER_BYTES)
        return BuildResult::STRING_TOO_LONG;
    if (output.size() < VOUCHER_CHECK_REQUEST_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    std::span<std::byte> body = output.first(VOUCHER_CHECK_REQUEST_BYTES);
    std::fill(body.begin(), body.end(), std::byte{0});
    body[0] = std::byte{countryId};
    WriteLittleEndian<uint16_t>(body, 1, static_cast<uint16_t>(voucher.size()));
    if (!voucher.empty())
        std::memcpy(body.data() + 1 + COUNT_BYTES, voucher.data(), voucher.size());
    *size = VOUCHER_CHECK_REQUEST_BYTES;
    return BuildResult::SUCCESS;
}

// --- Replies

bool IsFailureCode(uint32_t code)
{
    return (code & 0x80000000) != 0;
}

const char *DescribeReplyResult(ReplyResult result)
{
    switch (result) {
    case ReplyResult::SUCCESS:
        return "success";
    case ReplyResult::SERVICE_FAILED:
        return "the accounts service answered with a failure";
    case ReplyResult::TOO_SHORT:
        return "the reply is cut short";
    case ReplyResult::MALFORMED:
        return "the reply is malformed";
    }
    return "unknown";
}

ReplyResult ReadAccountReply(uint32_t code, std::span<const std::byte> body, AccountReply *reply)
{
    *reply = AccountReply{};
    if (IsFailureCode(code))
        return ReplyResult::SERVICE_FAILED;
    if (body.size() < ACCOUNT_REPLY_BYTES)
        return ReplyResult::TOO_SHORT;
    AccountReply read;
    read.userId = ReadLittleEndian<uint64_t>(body, REPLY_USER_ID_OFFSET);
    ReadField(body, REPLY_KEY_OFFSET, &read.key);
    ReadField(body, REPLY_DOMAIN_OFFSET, &read.domain);
    ReadField(body, REPLY_REALM_OFFSET, &read.realm);
    if (GetTextLength(read.domain) == read.domain.size() || GetTextLength(read.realm) == read.realm.size())
        return ReplyResult::MALFORMED;
    // No account has the user id 0, which marks an empty port, or a key of zeros: such a record is no account.
    if (read.userId == 0 || read.key == keys::AccountKey{})
        return ReplyResult::MALFORMED;
    *reply = read;
    return ReplyResult::SUCCESS;
}

size_t GetReservationReplyBytes(size_t maximumNames)
{
    return COUNT_BYTES + RESERVATION_REPLY_BYTES_PER_NAME * maximumNames;
}

ReplyResult ReadReservationReply(uint32_t code, std::span<const std::byte> body, std::span<ReservedName> names, size_t *count)
{
    *count = 0;
    for (ReservedName &name : names)
        name.fill('\0');
    if (IsFailureCode(code))
        return ReplyResult::SERVICE_FAILED;
    if (body.size() < COUNT_BYTES)
        return ReplyResult::TOO_SHORT;
    // The whole reply is checked before a name is copied.
    size_t nameCount = ReadLittleEndian<uint16_t>(body, 0);
    size_t offset = COUNT_BYTES;
    for (size_t index = 0; index < nameCount; index++) {
        if (offset == body.size())
            return ReplyResult::TOO_SHORT;
        size_t length = static_cast<size_t>(body[offset]);
        if (length == 0 || length > MAXIMUM_RESERVED_NAME_BYTES)
            return ReplyResult::MALFORMED;
        if (length > body.size() - offset - 1)
            return ReplyResult::TOO_SHORT;
        offset += 1 + length;
    }
    offset = COUNT_BYTES;
    for (size_t index = 0; index < std::min(nameCount, names.size()); index++) {
        size_t length = static_cast<size_t>(body[offset]);
        std::memcpy(names[index].data(), body.data() + offset + 1, length);
        offset += 1 + length;
    }
    *count = nameCount;
    return ReplyResult::SUCCESS;
}

// --- The stored account

uint32_t ComputeStamp(uint64_t fileTime)
{
    return static_cast<uint32_t>((fileTime - STAMP_BASE_TIME) / STAMP_STEP);
}

std::optional<keys::AccountRecord> MakeAccountRecord(const AccountReply &reply, std::string_view gamertag, std::optional<uint32_t> passcode,
                                                     uint32_t stamp)
{
    if (gamertag.empty() || gamertag.size() >= keys::GAMERTAG_BYTES)
        return std::nullopt;
    keys::AccountRecord account;
    account.userId = reply.userId;
    std::memcpy(account.gamertag.data(), gamertag.data(), gamertag.size());
    // A pass code whose first input is none is no pass code.
    if (passcode.has_value() && (*passcode & 0xFF) != 0) {
        account.userOptions = keys::OPTION_PASSCODE_REQUIRED;
        account.passcode = *passcode;
    }
    account.domain = reply.domain;
    account.realm = reply.realm;
    account.key = reply.key;
    account.stamp = stamp;
    return account;
}

}  // namespace xodk::online::accounts
