// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of an online service's accounts service, which a console asks through the security gateway like any
// other service (online/services/services.h) after a sign-in that needs no user: creating an account, recovering one
// onto this console, reserving a gamertag and checking a voucher. Each request is a fixed part in little-endian order
// followed by counted strings (a 16-bit count of bytes, then that many bytes of UTF-8 without a terminator); the reply
// to a creation and to a recovery is the 68-byte record the console's stored account is made from. A pass code is
// never part of a message: it stays in the stored record. Everything here works on byte buffers, so it builds and is
// tested on the PC (tests/online_host).
//
//     accounts::CreationRequest request;
//     request.machineId = machineId;
//     request.gamertag = "Somebody";
//     std::array<std::byte, accounts::MAXIMUM_CREATION_REQUEST_BYTES> body;
//     size_t size = 0;
//     accounts::BuildResult built = accounts::BuildCreationRequest(request, body, &size);
//     // ...the reply's X-Err code and body:
//     accounts::AccountReply reply;
//     if (accounts::ReadAccountReply(code, replyBody, &reply) == accounts::ReplyResult::SUCCESS)
//         record = accounts::MakeAccountRecord(reply, request.gamertag, passcode, accounts::ComputeStamp(fileTime));

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include "online/keys/keys.h"

namespace xodk::online::accounts {

// --- The service

// The paths of its requests. Its number in a sign-in is logon::SERVICE_ACCOUNTS (online/logon/logon.h).
inline constexpr char CREATION_PATH[] = "/xuacs/createowneracct.ashx";
inline constexpr char RECOVERY_PATH[] = "/xuacs/restoreaccount.ashx";
inline constexpr char RESERVATION_PATH[] = "/xuacs/reservename.ashx";
inline constexpr char VOUCHER_CHECK_PATH[] = "/xuacs/verifyvoucher.ashx";

// --- Requests

enum class BuildResult : uint8_t {
    SUCCESS,
    STRING_TOO_LONG,   // a string has more characters than its field takes
    BUFFER_TOO_SMALL,
};

[[nodiscard]] const char *DescribeBuildResult(BuildResult result);

// The most characters each string takes, counted as UTF-16 code units: a character outside the basic plane counts two.
inline constexpr size_t MAXIMUM_GAMERTAG_CHARACTERS = 15;
inline constexpr size_t MAXIMUM_NAME_CHARACTERS = 63;         // first name, last name, card holder
inline constexpr size_t MAXIMUM_STREET_CHARACTERS = 127;      // street lines and district
inline constexpr size_t MAXIMUM_CITY_CHARACTERS = 63;         // city and state
inline constexpr size_t MAXIMUM_POSTAL_CODE_CHARACTERS = 15;
inline constexpr size_t MAXIMUM_TELEPHONE_CHARACTERS = 11;    // prefix, number and extension each
inline constexpr size_t MAXIMUM_CARD_NUMBER_CHARACTERS = 23;
inline constexpr size_t MAXIMUM_EMAIL_CHARACTERS = 128;
inline constexpr size_t MAXIMUM_BANK_CHARACTERS = 63;         // bank code, branch code and check digits each
inline constexpr size_t MAXIMUM_VOUCHER_CHARACTERS = 25;

// The fixed part of a creation request, and the strings that follow it.
inline constexpr size_t CREATION_FIXED_BYTES = 0x22;
inline constexpr size_t CREATION_STRING_COUNT = 19;
// The longest body: every string at its most characters, three bytes of UTF-8 each.
inline constexpr size_t MAXIMUM_CREATION_REQUEST_BYTES = CREATION_FIXED_BYTES + 2 * CREATION_STRING_COUNT + 3 * 1124;

// What a new account is asked for with. Every string may be empty, and is then sent as the count 0.
struct CreationRequest {
    uint64_t machineId = 0;      // the user id of the console's machine account
    uint64_t birthDate = 0;      // a FILETIME
    bool operatorOffers = false; // the person takes offers from the service's operator
    bool partnerOffers = false;  // and from its partners
    uint8_t countryId = 0;
    uint16_t languageId = 0;     // the console's language setting
    uint8_t cardTypeId = 0;
    uint64_t cardExpiry = 0;     // a FILETIME

    // The strings in the order they are sent.
    std::string_view gamertag;
    std::string_view firstName;
    std::string_view lastName;
    std::string_view street1;
    std::string_view street2;
    std::string_view district;
    std::string_view city;
    std::string_view state;
    std::string_view postalCode;
    std::string_view telephonePrefix;
    std::string_view telephoneNumber;
    std::string_view telephoneExtension;
    std::string_view cardHolder;
    std::string_view cardNumber;
    std::string_view email;
    std::string_view bankCode;
    std::string_view branchCode;
    std::string_view checkDigits;
    std::string_view voucher;
};

// Writes the body of a creation request: the machine's id, a title id of 0, the fixed fields and the 19 strings.
[[nodiscard]] BuildResult BuildCreationRequest(const CreationRequest &request, std::span<std::byte> output, size_t *size);

inline constexpr size_t RECOVERY_FIXED_BYTES = 8;
inline constexpr size_t RECOVERY_STRING_COUNT = 7;
inline constexpr size_t MAXIMUM_RECOVERY_REQUEST_BYTES = RECOVERY_FIXED_BYTES + 2 * RECOVERY_STRING_COUNT + 3 * 149;

// What proves an account is the person's: the gamertag with details given when the account was made.
struct RecoveryRequest {
    uint64_t machineId = 0;

    // The strings in the order they are sent.
    std::string_view gamertag;
    std::string_view telephonePrefix;
    std::string_view telephoneNumber;
    std::string_view telephoneExtension;
    std::string_view postalCode;
    std::string_view cardHolder;
    std::string_view cardNumber;
};

// Writes the body of a recovery request: the machine's id and the 7 strings.
[[nodiscard]] BuildResult BuildRecoveryRequest(const RecoveryRequest &request, std::span<std::byte> output, size_t *size);

inline constexpr size_t RESERVATION_FIXED_BYTES = 11;
inline constexpr size_t MAXIMUM_RESERVATION_REQUEST_BYTES = RESERVATION_FIXED_BYTES + 2 + 3 * MAXIMUM_GAMERTAG_CHARACTERS;

struct ReservationRequest {
    uint64_t machineId = 0;
    uint8_t countryId = 0;
    uint16_t maximumNames = 0;  // how many names the reply may carry
    std::string_view gamertag;
};

// Writes the body of a gamertag reservation: the machine's id, the country, the number of names wanted and the
// gamertag as a counted string.
[[nodiscard]] BuildResult BuildReservationRequest(const ReservationRequest &request, std::span<std::byte> output, size_t *size);

// A voucher check's body is always this long: the country, a count and room for the longest voucher in UTF-8.
inline constexpr size_t MAXIMUM_VOUCHER_BYTES = 75;
inline constexpr size_t VOUCHER_CHECK_REQUEST_BYTES = 3 + MAXIMUM_VOUCHER_BYTES;

// Writes the body of a voucher check: the country, the voucher's count of bytes and the voucher, the rest zeros. It
// names neither the console nor a user. STRING_TOO_LONG for a voucher of more than MAXIMUM_VOUCHER_BYTES bytes.
[[nodiscard]] BuildResult BuildVoucherCheckRequest(uint8_t countryId, std::string_view voucher, std::span<std::byte> output, size_t *size);

// --- Replies

// The code of a request the service's own client library reports as done.
inline constexpr uint32_t CODE_DONE = 0x001500F0;

// True for a code that says a request failed: the service's X-Err, or the code of a request that got no reply.
[[nodiscard]] bool IsFailureCode(uint32_t code);

enum class ReplyResult : uint8_t {
    SUCCESS,
    SERVICE_FAILED,  // the service's code is a failure: the caller passes it on as it is
    TOO_SHORT,       // the body ends before the record does
    MALFORMED,       // a text of the record is not terminated, its user id is 0 or its key all zeros, or a name entry
                     // has a length no name has
};

[[nodiscard]] const char *DescribeReplyResult(ReplyResult result);

inline constexpr size_t ACCOUNT_REPLY_BYTES = 68;

// What the service answers a creation and a recovery with. It names no gamertag, options or pass code.
struct AccountReply {
    uint64_t userId = 0;
    keys::AccountKey key{};  // the account's long-term key
    std::array<char, keys::DOMAIN_BYTES> domain{};
    std::array<char, keys::REALM_BYTES> realm{};
};

// Reads the reply to a creation or a recovery, whose code is the reply's X-Err or 0 without one. A failure code is
// SERVICE_FAILED whatever the body holds; a code of zero or above is success, and the body must then hold the whole
// record with its domain and realm terminated, a user id that is not 0 and a key that is not all zeros. reply is all
// zeros unless SUCCESS.
[[nodiscard]] ReplyResult ReadAccountReply(uint32_t code, std::span<const std::byte> body, AccountReply *reply);

// A name of a reservation's reply: up to 16 bytes of UTF-8 and the terminating zero.
inline constexpr size_t MAXIMUM_RESERVED_NAME_BYTES = 16;
using ReservedName = std::array<char, MAXIMUM_RESERVED_NAME_BYTES + 1>;

// The room a reservation's reply needs for maximumNames names.
[[nodiscard]] size_t GetReservationReplyBytes(size_t maximumNames);

// Reads the reply to a reservation: a 16-bit count, then for each name a byte of length (1 to 16) and that many bytes.
// As many names as names takes are copied; count is how many the reply holds. A failure code is SERVICE_FAILED; a code
// above zero is the service's own word on a request that did not fail, which the caller passes on with the names.
[[nodiscard]] ReplyResult ReadReservationReply(uint32_t code, std::span<const std::byte> body, std::span<ReservedName> names, size_t *count);

// --- The stored account

// The stamp of a user's stored record written at fileTime (100 ns units since 1601): the count of 2-second steps
// since 2000-01-11 20:32:36 UTC, its low 32 bits. Of two records of one user the larger stamp is the newer.
[[nodiscard]] uint32_t ComputeStamp(uint64_t fileTime);

// The record a console stores for the account of a reply: the reply's user id, key, domain and realm, the gamertag as
// the person typed it (the service cannot change its spelling), the pass code's four inputs with the option that
// asks for them, or neither, and the stamp. None for a gamertag that is empty or longer than the record's 15 bytes.
[[nodiscard]] std::optional<keys::AccountRecord> MakeAccountRecord(const AccountReply &reply, std::string_view gamertag,
                                                                   std::optional<uint32_t> passcode, uint32_t stamp);

}  // namespace xodk::online::accounts
