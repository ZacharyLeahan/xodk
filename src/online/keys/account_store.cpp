// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The accounts on the hard disk (online/keys/keys.h): the machine account in configuration sector 1, and the users in
// sectors 4 to 11 as the index in sector 3 lists them, read, found by user, stored and removed. Reads and writes go through
// ConsoleAccess.

#include "online/keys/keys.h"

#include <algorithm>

namespace xodk::online::keys {

namespace {

// Reads a configuration sector and takes its payload out.
Result ReadPayload(ConsoleAccess &console, uint32_t sectorIndex, SectorPayload *payload)
{
    std::array<std::byte, SECTOR_BYTES> sector;
    if (!console.ReadSector(sectorIndex, sector)) {
        payload->fill(std::byte{0});
        return Result::READ_FAILED;
    }
    return ParseSector(sector, payload);
}

// The whole record of the slot the index names in use, into account; false when its sector or its record is not whole.
bool LoadSlotAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, const UserIndex &index, uint32_t slot,
                     AccountRecord *account)
{
    SectorPayload payload;
    if (ReadPayload(console, LocateSector(FIRST_USER_SECTOR + slot, environmentTag), &payload) != Result::SUCCESS)
        return false;
    return ParseAccountRecord(payload, ProtectUserAccount(hardDiskKey, index[slot].vector), account) == Result::SUCCESS;
}

// The index of user accounts for a store. A sector that is not one, as on a disk that never held an account, gives an
// empty index over an empty payload; READ_FAILED when the disk refuses the read.
Result ReadIndexForStore(ConsoleAccess &console, uint32_t indexSector, SectorPayload *payload)
{
    Result read = ReadPayload(console, indexSector, payload);
    return read == Result::READ_FAILED ? read : Result::SUCCESS;
}

// The slot a record of userId goes to by the index: the slot with a whole record of the user, else the first that is
// unused or holds no whole record.
std::optional<uint32_t> ChooseStoreSlot(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey,
                                        const UserIndex &index, std::optional<uint64_t> userId, bool *replaces)
{
    std::optional<uint32_t> free;
    *replaces = false;
    for (uint32_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        if (index[slot].inUse == 0) {
            if (!free.has_value())
                free = slot;
            continue;
        }
        AccountRecord account;
        if (!LoadSlotAccount(console, environmentTag, hardDiskKey, index, slot, &account)) {
            if (!free.has_value())
                free = slot;
            continue;
        }
        if (userId.has_value() && account.userId == *userId) {
            *replaces = true;
            return slot;
        }
    }
    return free;
}

}  // namespace

Result LoadMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, AccountRecord *account)
{
    *account = AccountRecord{};
    SectorPayload payload;
    Result result = ReadPayload(console, LocateSector(MACHINE_ACCOUNT_SECTOR, environmentTag), &payload);
    if (result != Result::SUCCESS)
        return result;
    return ParseAccountRecord(payload, ProtectMachineAccount(hardDiskKey), account);
}

Result SaveMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, const AccountRecord &account)
{
    // The rest of the payload stays as the sector has it; an absent sector gives zeros.
    SectorPayload payload;
    uint32_t sectorIndex = LocateSector(MACHINE_ACCOUNT_SECTOR, environmentTag);
    static_cast<void>(ReadPayload(console, sectorIndex, &payload));
    Result result = WriteAccountRecord(account, ProtectMachineAccount(hardDiskKey), std::span(payload).first<ACCOUNT_RECORD_BYTES>());
    if (result != Result::SUCCESS)
        return result;
    std::array<std::byte, SECTOR_BYTES> sector;
    BuildSector(payload, sector);
    return console.WriteSector(sectorIndex, sector) ? Result::SUCCESS : Result::WRITE_FAILED;
}

Result DeleteMachineAccount(ConsoleAccess &console, std::string_view environmentTag)
{
    const SectorPayload emptyPayload{};
    std::array<std::byte, SECTOR_BYTES> sector;
    BuildSector(emptyPayload, sector);
    return console.WriteSector(LocateSector(MACHINE_ACCOUNT_SECTOR, environmentTag), sector) ? Result::SUCCESS : Result::WRITE_FAILED;
}

size_t LoadUserAccounts(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, std::span<AccountRecord> users)
{
    SectorPayload payload;
    if (ReadPayload(console, LocateSector(USER_INDEX_SECTOR, environmentTag), &payload) != Result::SUCCESS)
        return 0;
    UserIndex index = ParseUserIndex(payload);
    size_t count = 0;
    for (uint32_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        if (index[slot].inUse == 0)
            continue;
        AccountRecord account;
        if (!LoadSlotAccount(console, environmentTag, hardDiskKey, index, slot, &account))
            continue;
        auto known = std::find_if(users.begin(), users.begin() + count, [&account](const AccountRecord &user) {
            return user.userId == account.userId;
        });
        if (known != users.begin() + count) {
            if (account.stamp > known->stamp)
                *known = account;
            continue;
        }
        if (count == users.size())
            break;
        users[count] = account;
        count++;
    }
    return count;
}

std::optional<uint32_t> FindUserAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, uint64_t userId,
                                        AccountRecord *account)
{
    *account = AccountRecord{};
    SectorPayload payload;
    if (ReadPayload(console, LocateSector(USER_INDEX_SECTOR, environmentTag), &payload) != Result::SUCCESS)
        return std::nullopt;
    UserIndex index = ParseUserIndex(payload);
    std::optional<uint32_t> found;
    for (uint32_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        AccountRecord read;
        if (index[slot].inUse == 0 || !LoadSlotAccount(console, environmentTag, hardDiskKey, index, slot, &read) || read.userId != userId)
            continue;
        // The first slot stands against a later one with the same stamp, as LoadUserAccounts keeps it.
        if (found.has_value() && read.stamp <= account->stamp)
            continue;
        found = slot;
        *account = read;
    }
    return found;
}

Result DeleteUserAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, uint64_t userId)
{
    SectorPayload indexPayload;
    uint32_t indexSector = LocateSector(USER_INDEX_SECTOR, environmentTag);
    Result read = ReadPayload(console, indexSector, &indexPayload);
    if (read != Result::SUCCESS)
        return read;
    UserIndex index = ParseUserIndex(indexPayload);
    const SectorPayload emptyPayload{};
    std::array<std::byte, SECTOR_BYTES> sector;
    BuildSector(emptyPayload, sector);
    bool found = false;
    for (uint32_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        AccountRecord account;
        if (index[slot].inUse == 0 || !LoadSlotAccount(console, environmentTag, hardDiskKey, index, slot, &account) || account.userId != userId)
            continue;
        if (!console.WriteSector(LocateSector(FIRST_USER_SECTOR + slot, environmentTag), sector))
            return Result::WRITE_FAILED;
        index[slot] = UserSlot{};
        found = true;
    }
    if (!found)
        return Result::NO_ACCOUNT;
    WriteUserIndex(index, &indexPayload);
    BuildSector(indexPayload, sector);
    return console.WriteSector(indexSector, sector) ? Result::SUCCESS : Result::WRITE_FAILED;
}

Result FindUserStoreSlot(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, std::optional<uint64_t> userId,
                         uint32_t *slot)
{
    SectorPayload indexPayload;
    Result read = ReadIndexForStore(console, LocateSector(USER_INDEX_SECTOR, environmentTag), &indexPayload);
    if (read != Result::SUCCESS)
        return read;
    bool replaces = false;
    std::optional<uint32_t> chosen = ChooseStoreSlot(console, environmentTag, hardDiskKey, ParseUserIndex(indexPayload), userId, &replaces);
    if (!chosen.has_value())
        return Result::NO_FREE_SLOT;
    *slot = *chosen;
    return Result::SUCCESS;
}

Result StoreUserAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, const AccountRecord &account,
                        const CipherVector &vector, uint32_t *slot)
{
    SectorPayload indexPayload;
    uint32_t indexSector = LocateSector(USER_INDEX_SECTOR, environmentTag);
    Result read = ReadIndexForStore(console, indexSector, &indexPayload);
    if (read != Result::SUCCESS)
        return read;
    UserIndex index = ParseUserIndex(indexPayload);
    bool replaces = false;
    std::optional<uint32_t> chosen = ChooseStoreSlot(console, environmentTag, hardDiskKey, index, account.userId, &replaces);
    if (!chosen.has_value())
        return Result::NO_FREE_SLOT;

    // A replaced account keeps what its sector holds behind the record.
    SectorPayload payload{};
    uint32_t slotSector = LocateSector(FIRST_USER_SECTOR + *chosen, environmentTag);
    if (replaces && ReadPayload(console, slotSector, &payload) != Result::SUCCESS)
        payload.fill(std::byte{0});
    AccountRecord stored = account;
    stored.userFlags = 0;
    stored.userOptions &= ~OPTION_MEMORY_UNIT_MASK;
    Result written = WriteAccountRecord(stored, ProtectUserAccount(hardDiskKey, vector), std::span(payload).first<ACCOUNT_RECORD_BYTES>());
    if (written != Result::SUCCESS)
        return written;
    std::array<std::byte, SECTOR_BYTES> sector;
    BuildSector(payload, sector);
    if (!console.WriteSector(slotSector, sector))
        return Result::WRITE_FAILED;
    index[*chosen].inUse = 1;
    index[*chosen].vector = vector;
    WriteUserIndex(index, &indexPayload);
    BuildSector(indexPayload, sector);
    if (!console.WriteSector(indexSector, sector))
        return Result::WRITE_FAILED;
    if (slot != nullptr)
        *slot = *chosen;
    return Result::SUCCESS;
}

}  // namespace xodk::online::keys
