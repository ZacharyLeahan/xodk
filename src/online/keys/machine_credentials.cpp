// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The name and key a console asks for its machine account with (online/keys/keys.h). A retail console uses its serial
// number and the online key in its EEPROM, which is stored under RC4 with a key made from the hard-disk key, whatever
// that key is. A console the kernel reports as a development kit, or one whose serial number or online key cannot be
// read, uses twelve digits made from its Ethernet address and one key all kits share.

#include "online/keys/keys.h"

#include <algorithm>
#include <cstring>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>

namespace xodk::online::keys {

namespace {

// The HMAC key that turns the hard-disk key into the RC4 key of the stored online key.
constexpr std::array<uint8_t, KEY_BYTES> ONLINE_KEY_WRAP = {0x60, 0x59, 0xE8, 0x2E, 0xDF, 0xBF, 0x7F, 0xD3,
                                                            0x23, 0x35, 0x74, 0x2A, 0x64, 0x8B, 0xB1, 0x2C};

// The key of every development kit's first credentials.
constexpr std::array<uint8_t, KEY_BYTES> DEVELOPMENT_KIT_KEY = {0xB2, 0x74, 0xD2, 0x92, 0xFE, 0x16, 0xA0, 0x17,
                                                                0x58, 0x70, 0xDB, 0x61, 0x7B, 0x02, 0xD0, 0xAD};

// The HMAC key that turns an Ethernet address into a development kit's twelve digits, and the two digits that are
// always '9'.
constexpr std::string_view DEVELOPMENT_KIT_NAME_KEY = "999999999999";
constexpr size_t FIRST_FIXED_DIGIT = 8;
constexpr size_t SECOND_FIXED_DIGIT = 9;

MachineCredentials MakeDevelopmentKitCredentials(std::span<const std::byte, ETHERNET_ADDRESS_BYTES> ethernetAddress)
{
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(std::as_bytes(std::span(DEVELOPMENT_KIT_NAME_KEY)), ethernetAddress);
    MachineCredentials credentials;
    for (size_t index = 0; index < SERIAL_NUMBER_CHARACTERS; index++)
        credentials.name[index] = static_cast<char>('0' + static_cast<uint8_t>(digest[index]) % 10);
    credentials.name[FIRST_FIXED_DIGIT] = '9';
    credentials.name[SECOND_FIXED_DIGIT] = '9';
    std::memcpy(credentials.key.data(), DEVELOPMENT_KIT_KEY.data(), KEY_BYTES);
    return credentials;
}

}  // namespace

AccountKey UnwrapOnlineKey(std::span<const std::byte, KEY_BYTES> storedOnlineKey, const ConsoleKey &hardDiskKey)
{
    crypto::hash::SHA1Digest streamKey = crypto::hash::ComputeHMACSHA1(std::as_bytes(std::span(ONLINE_KEY_WRAP)), hardDiskKey);
    crypto::cipher::RC4Stream stream(streamKey);
    AccountKey key;
    stream.Process(storedOnlineKey, key);
    return key;
}

// A hard-disk key of zeros does not count against a console: XODK unwraps the online key under it like under any
// other key. Development kits ship with an unlocked disk and a hard-disk key of zeros beside a serial number and an
// online key of their own, and a kit whose kernel does not report it as one signs in with those. (The service's own
// client library takes such a console for one without credentials.)
bool HasRetailCredentials(const ConsoleIdentity &identity)
{
    return !identity.developmentKit && identity.hasSerialNumber && identity.hasOnlineKey;
}

MachineCredentials SelectMachineCredentials(const ConsoleIdentity &identity, std::span<const std::byte, ETHERNET_ADDRESS_BYTES> ethernetAddress)
{
    if (!HasRetailCredentials(identity))
        return MakeDevelopmentKitCredentials(ethernetAddress);
    MachineCredentials credentials;
    std::memcpy(credentials.name.data(), identity.serialNumber.data(), SERIAL_NUMBER_CHARACTERS);
    credentials.key = UnwrapOnlineKey(identity.storedOnlineKey, identity.hardDiskKey);
    return credentials;
}

}  // namespace xodk::online::keys
