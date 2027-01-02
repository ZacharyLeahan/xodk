// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tickets looked up in and written to the ticket caches through their storage (online/ticket_cache/ticket_cache.h): a
// look-up reads the kind's file whole, finds the entry and judges the ticket's age; an expired ticket and one whose
// session key does not decrypt are deleted. A file that is absent or damaged reads as an empty cache and is made anew
// by the next write. The file's buffer comes from the heap for the length of one call. The users' sign-in times, in
// their one-sector file, are read and written here as well.

#include "online/ticket_cache/ticket_cache.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::ticket_cache {

// --- Files in memory

bool MemoryCacheStorage::ReadCacheFile(CacheKind kind, std::span<std::byte> file)
{
    const std::vector<std::byte> &stored = GetFile(kind);
    if (stored.empty() || stored.size() != file.size())
        return false;
    std::copy(stored.begin(), stored.end(), file.begin());
    return true;
}

bool MemoryCacheStorage::WriteCacheFile(CacheKind kind, std::span<const std::byte> file)
{
    GetFile(kind).assign(file.begin(), file.end());
    return true;
}

bool MemoryCacheStorage::DeleteCacheFile(CacheKind kind)
{
    GetFile(kind).clear();
    return true;
}

std::vector<std::byte> &MemoryCacheStorage::GetFile(CacheKind kind)
{
    return files[static_cast<size_t>(kind)];
}

// --- Tickets in the cache

const char *DescribeLookup(Lookup lookup)
{
    switch (lookup) {
    case Lookup::FRESH:
        return "fresh";
    case Lookup::AGEING:
        return "past the middle of its life";
    case Lookup::MISSING:
        return "missing";
    }
    return "unknown";
}

namespace {

// A kind's file in memory.
struct LoadedFile {
    std::unique_ptr<std::byte[]> bytes;
    size_t size = 0;

    [[nodiscard]] std::span<std::byte> Get() const
    {
        return std::span(bytes.get(), size);
    }
};

// Reads the kind's file. A file that is absent or no cache gives an empty cache when makeNew is set, and nothing
// (bytes null) otherwise; so does a heap without room for the file.
LoadedFile LoadFile(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, bool makeNew)
{
    LoadedFile file;
    file.size = GetCacheShape(kind).fileBytes;
    file.bytes.reset(new (std::nothrow) std::byte[file.size]);
    if (file.bytes == nullptr)
        return file;
    if (storage.ReadCacheFile(kind, file.Get()) && CheckCacheFile(kind, hardDiskKey, file.Get()) == Result::SUCCESS)
        return file;
    if (!makeNew || FormatCacheFile(kind, hardDiskKey, file.Get()) != Result::SUCCESS)
        file.bytes.reset();
    return file;
}

// Deletes the entry with this key and writes the file back.
void DropEntry(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, const LoadedFile &file, std::span<const std::byte> entryKey)
{
    if (DeleteCacheEntry(kind, hardDiskKey, file.Get(), entryKey) == Result::SUCCESS) {
        // A failed write leaves the entry, which the next look-up drops again.
        static_cast<void>(storage.WriteCacheFile(kind, file.Get()));
    }
}

// What a parsed entry's ticket is good for now; an entry that is to be deleted reads as MISSING with *drop set.
Lookup JudgeEntry(Result parsed, const kerberos::TicketGrant &grant, uint64_t now, bool *drop)
{
    *drop = parsed == Result::KEY_CHECK_FAILED;
    if (parsed != Result::SUCCESS)
        return Lookup::MISSING;
    switch (kerberos::ClassifyTicketAge(now, grant.startTime, grant.endTime)) {
    case kerberos::TicketAge::FRESH:
        return Lookup::FRESH;
    case kerberos::TicketAge::AGEING:
        return Lookup::AGEING;
    case kerberos::TicketAge::EXPIRED:
        break;
    }
    *drop = true;
    return Lookup::MISSING;
}

}  // namespace

Lookup LookUpCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                            const TicketOwners &owners, uint64_t now, CombinedTicket *ticket)
{
    *ticket = CombinedTicket{};
    LoadedFile file = LoadFile(storage, CacheKind::COMBINED_TICKET, hardDiskKey, false);
    if (file.bytes == nullptr)
        return Lookup::MISSING;
    CombinedKey key = MakeCombinedKey(owners);
    std::array<std::byte, COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, COMBINED_RECORD_BYTES> record;
    if (FindCacheEntry(CacheKind::COMBINED_TICKET, hardDiskKey, file.Get(), key, indexData, record) != Result::SUCCESS)
        return Lookup::MISSING;
    bool drop = false;
    Lookup lookup = JudgeEntry(ParseCombinedTicket(indexData, record, userKeys, hardDiskKey, ticket), ticket->grant, now, &drop);
    if (drop)
        DropEntry(storage, CacheKind::COMBINED_TICKET, hardDiskKey, file, key);
    if (lookup == Lookup::MISSING)
        *ticket = CombinedTicket{};
    return lookup;
}

Lookup LookUpServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                           const ServiceTicket &wanted, uint64_t now, ServiceTicket *ticket)
{
    *ticket = ServiceTicket{};
    LoadedFile file = LoadFile(storage, CacheKind::SERVICE_TICKET, hardDiskKey, false);
    if (file.bytes == nullptr)
        return Lookup::MISSING;
    ServiceKey key = MakeServiceKey(wanted);
    std::array<std::byte, SERVICE_INDEX_BYTES> indexData;
    std::array<std::byte, SERVICE_RECORD_BYTES> record;
    if (FindCacheEntry(CacheKind::SERVICE_TICKET, hardDiskKey, file.Get(), key, indexData, record) != Result::SUCCESS)
        return Lookup::MISSING;
    bool drop = false;
    Lookup lookup = JudgeEntry(ParseServiceTicket(indexData, record, userKeys, hardDiskKey, ticket), ticket->grant, now, &drop);
    if (drop)
        DropEntry(storage, CacheKind::SERVICE_TICKET, hardDiskKey, file, key);
    if (lookup == Lookup::MISSING)
        *ticket = ServiceTicket{};
    return lookup;
}

void DeleteTicket(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> entryKey)
{
    LoadedFile file = LoadFile(storage, kind, hardDiskKey, false);
    if (file.bytes == nullptr)
        return;
    DropEntry(storage, kind, hardDiskKey, file, entryKey);
}

bool StoreCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                         const CombinedTicket &ticket)
{
    std::array<std::byte, COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, COMBINED_RECORD_BYTES> record;
    if (WriteCombinedTicket(ticket, userKeys, hardDiskKey, indexData, record) != Result::SUCCESS)
        return false;
    LoadedFile file = LoadFile(storage, CacheKind::COMBINED_TICKET, hardDiskKey, true);
    if (file.bytes == nullptr || StoreCacheEntry(CacheKind::COMBINED_TICKET, hardDiskKey, file.Get(), indexData, record) != Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(CacheKind::COMBINED_TICKET, file.Get());
}

bool StoreServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                        const ServiceTicket &ticket)
{
    std::array<std::byte, SERVICE_INDEX_BYTES> indexData;
    std::array<std::byte, SERVICE_RECORD_BYTES> record;
    if (WriteServiceTicket(ticket, userKeys, hardDiskKey, indexData, record) != Result::SUCCESS)
        return false;
    LoadedFile file = LoadFile(storage, CacheKind::SERVICE_TICKET, hardDiskKey, true);
    if (file.bytes == nullptr || StoreCacheEntry(CacheKind::SERVICE_TICKET, hardDiskKey, file.Get(), indexData, record) != Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(CacheKind::SERVICE_TICKET, file.Get());
}

// --- Machine accounts kept by service

namespace {

// The first byte of a copy's key: whose it is.
constexpr std::byte ACCOUNT_KEY_UNASSIGNED{0};
constexpr std::byte ACCOUNT_KEY_SERVICE_DOMAIN{1};
constexpr size_t ACCOUNT_KEY_VALUE_OFFSET = 4;

using StoredAccount = std::array<std::byte, keys::ACCOUNT_RECORD_BYTES>;

char LowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

}  // namespace

MachineAccountKey MakeServiceAccountKey(std::string_view domain)
{
    MachineAccountKey entryKey{};
    entryKey[0] = ACCOUNT_KEY_SERVICE_DOMAIN;
    size_t length = std::min(domain.size(), entryKey.size() - ACCOUNT_KEY_VALUE_OFFSET);
    for (size_t index = 0; index < length; index++)
        entryKey[ACCOUNT_KEY_VALUE_OFFSET + index] = static_cast<std::byte>(LowerCase(domain[index]));
    return entryKey;
}

bool IsSameDomain(std::string_view first, std::string_view second)
{
    return std::ranges::equal(first, second, [](char one, char other) {
        return LowerCase(one) == LowerCase(other);
    });
}

MachineAccountKey MakeUnassignedAccountKey(const keys::AccountRecord &account, const keys::ConsoleKey &hardDiskKey)
{
    std::array<std::byte, sizeof(uint64_t) + keys::GAMERTAG_BYTES + keys::DOMAIN_BYTES + keys::REALM_BYTES + keys::KEY_BYTES> plain{};
    WriteLittleEndian<uint64_t>(plain, 0, account.userId);
    size_t position = sizeof(uint64_t);
    std::memcpy(plain.data() + position, account.gamertag.data(), account.gamertag.size());
    position += account.gamertag.size();
    std::memcpy(plain.data() + position, account.domain.data(), account.domain.size());
    position += account.domain.size();
    std::memcpy(plain.data() + position, account.realm.data(), account.realm.size());
    position += account.realm.size();
    std::memcpy(plain.data() + position, account.key.data(), account.key.size());
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(hardDiskKey, plain);
    plain.fill(std::byte{0});
    MachineAccountKey entryKey{};
    entryKey[0] = ACCOUNT_KEY_UNASSIGNED;
    std::copy_n(digest.begin(), entryKey.size() - ACCOUNT_KEY_VALUE_OFFSET, entryKey.begin() + ACCOUNT_KEY_VALUE_OFFSET);
    return entryKey;
}

bool IsSameMachineAccount(const keys::AccountRecord &first, const keys::AccountRecord &second)
{
    return first.userId == second.userId && first.gamertag == second.gamertag && first.domain == second.domain && first.realm == second.realm &&
           first.key == second.key;
}

bool FindMachineAccount(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, const MachineAccountKey &entryKey, keys::AccountRecord *account)
{
    *account = keys::AccountRecord{};
    LoadedFile file = LoadFile(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, false);
    if (file.bytes == nullptr)
        return false;
    MachineAccountKey indexData;
    StoredAccount record;
    if (FindCacheEntry(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), entryKey, indexData, record) != Result::SUCCESS)
        return false;
    return keys::ParseAccountRecord(record, keys::ProtectMachineAccount(hardDiskKey), account) == keys::Result::SUCCESS;
}

bool StoreMachineAccount(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, const MachineAccountKey &entryKey,
                         const keys::AccountRecord &account)
{
    StoredAccount record;
    if (keys::WriteAccountRecord(account, keys::ProtectMachineAccount(hardDiskKey), record) != keys::Result::SUCCESS)
        return false;
    LoadedFile file = LoadFile(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, true);
    if (file.bytes == nullptr)
        return false;
    MachineAccountKey indexData;
    StoredAccount kept;
    keys::AccountRecord keptAccount;
    bool isKept = FindCacheEntry(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), entryKey, indexData, kept) == Result::SUCCESS &&
                  keys::ParseAccountRecord(kept, keys::ProtectMachineAccount(hardDiskKey), &keptAccount) == keys::Result::SUCCESS &&
                  IsSameMachineAccount(keptAccount, account);
    if (isKept)
        return true;
    if (StoreCacheEntry(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), entryKey, record) != Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(CacheKind::MACHINE_ACCOUNTS, file.Get());
}

void DeleteMachineAccount(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, const MachineAccountKey &entryKey)
{
    DeleteTicket(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, entryKey);
}

size_t ListUnassignedMachineAccounts(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<keys::AccountRecord> accounts)
{
    LoadedFile file = LoadFile(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, false);
    if (file.bytes == nullptr)
        return 0;
    size_t count = 0;
    for (size_t slot = 0; slot < MACHINE_ACCOUNT_SLOTS && count < accounts.size(); slot++) {
        MachineAccountKey indexData;
        StoredAccount record;
        if (ReadCacheSlot(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), slot, indexData, record) != Result::SUCCESS ||
            indexData[0] != ACCOUNT_KEY_UNASSIGNED)
            continue;
        if (keys::ParseAccountRecord(record, keys::ProtectMachineAccount(hardDiskKey), &accounts[count]) == keys::Result::SUCCESS)
            count++;
    }
    return count;
}

namespace {

// The key of the first copy that is the service's, from the file's slots.
std::optional<MachineAccountKey> FindServiceCopy(const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file, std::string_view domain)
{
    const MachineAccountKey serviceKey = MakeServiceAccountKey(domain);
    for (size_t slot = 0; slot < MACHINE_ACCOUNT_SLOTS; slot++) {
        MachineAccountKey entryKey;
        StoredAccount record;
        if (ReadCacheSlot(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file, slot, entryKey, record) != Result::SUCCESS)
            continue;
        if (entryKey == serviceKey)
            return entryKey;
        keys::AccountRecord account;
        if (keys::ParseAccountRecord(record, keys::ProtectMachineAccount(hardDiskKey), &account) == keys::Result::SUCCESS &&
            IsSameDomain(std::string_view(account.domain.data(), strnlen(account.domain.data(), account.domain.size())), domain))
            return entryKey;
    }
    return std::nullopt;
}

}  // namespace

bool FindServiceMachineAccount(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::string_view domain, keys::AccountRecord *account)
{
    if (FindMachineAccount(storage, hardDiskKey, MakeServiceAccountKey(domain), account))
        return true;
    LoadedFile file = LoadFile(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, false);
    if (file.bytes == nullptr)
        return false;
    std::optional<MachineAccountKey> entryKey = FindServiceCopy(hardDiskKey, file.Get(), domain);
    return entryKey.has_value() && FindMachineAccount(storage, hardDiskKey, *entryKey, account);
}

bool DeleteServiceMachineAccounts(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::string_view domain, bool *removed)
{
    *removed = false;
    LoadedFile file = LoadFile(storage, CacheKind::MACHINE_ACCOUNTS, hardDiskKey, false);
    if (file.bytes == nullptr)
        return true;
    const StoredAccount empty{};
    // Each round frees one slot, so there are no more rounds than slots.
    for (size_t round = 0; round < MACHINE_ACCOUNT_SLOTS; round++) {
        std::optional<MachineAccountKey> entryKey = FindServiceCopy(hardDiskKey, file.Get(), domain);
        if (!entryKey.has_value())
            break;
        if (StoreCacheEntry(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), *entryKey, empty) != Result::SUCCESS ||
            DeleteCacheEntry(CacheKind::MACHINE_ACCOUNTS, hardDiskKey, file.Get(), *entryKey) != Result::SUCCESS)
            return false;
        *removed = true;
    }
    return !*removed || storage.WriteCacheFile(CacheKind::MACHINE_ACCOUNTS, file.Get());
}

bool ClearMachineAccounts(CacheStorage &storage)
{
    return storage.DeleteCacheFile(CacheKind::MACHINE_ACCOUNTS);
}

// --- Clearing the tickets

const char *DescribeClearResult(ClearResult result)
{
    switch (result) {
    case ClearResult::SUCCESS:
        return "success";
    case ClearResult::NOT_A_CACHE:
        return "a ticket file is damaged";
    case ClearResult::OUT_OF_MEMORY:
        return "out of memory";
    case ClearResult::WRITE_FAILED:
        return "a ticket file could not be written";
    }
    return "unknown";
}

namespace {

// Frees the entries of one kind's file and writes it back when it held any.
ClearResult ClearFile(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey)
{
    size_t size = GetCacheShape(kind).fileBytes;
    std::unique_ptr<std::byte[]> bytes(new (std::nothrow) std::byte[size]);
    if (bytes == nullptr)
        return ClearResult::OUT_OF_MEMORY;
    std::span<std::byte> file(bytes.get(), size);
    if (!storage.ReadCacheFile(kind, file))
        return ClearResult::SUCCESS;
    if (CheckCacheFile(kind, hardDiskKey, file) != Result::SUCCESS)
        return ClearResult::NOT_A_CACHE;
    bool changed = false;
    if (DeleteCacheEntries(kind, hardDiskKey, file, &changed) != Result::SUCCESS)
        return ClearResult::NOT_A_CACHE;
    if (changed && !storage.WriteCacheFile(kind, file))
        return ClearResult::WRITE_FAILED;
    return ClearResult::SUCCESS;
}

}  // namespace

ClearResult ClearTickets(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey)
{
    // The service tickets first: they are what names a service's gateway.
    ClearResult service = ClearFile(storage, CacheKind::SERVICE_TICKET, hardDiskKey);
    ClearResult combined = ClearFile(storage, CacheKind::COMBINED_TICKET, hardDiskKey);
    return service != ClearResult::SUCCESS ? service : combined;
}

// --- When users last signed in

namespace {

// An entry's index data: the user's id, the time, and eight bytes that are 0.
constexpr size_t LOGON_TIME_OFFSET = 8;

using LogonTimesFile = std::array<std::byte, CACHE_SECTOR_BYTES>;

}  // namespace

bool StoreLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, uint64_t time)
{
    LogonTimesFile file;
    bool isCache = storage.ReadCacheFile(CacheKind::LOGON_TIMES, file) && CheckCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) == Result::SUCCESS;
    if (!isCache && FormatCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) != Result::SUCCESS)
        return false;
    for (uint64_t userId : userIds) {
        std::array<std::byte, LOGON_TIME_INDEX_BYTES> indexData{};
        WriteLittleEndian<uint64_t>(indexData, 0, userId);
        WriteLittleEndian<uint64_t>(indexData, LOGON_TIME_OFFSET, time);
        // A user whose entry cannot be written is left out; the others are written.
        static_cast<void>(StoreCacheEntry(CacheKind::LOGON_TIMES, hardDiskKey, file, indexData, {}));
    }
    return storage.WriteCacheFile(CacheKind::LOGON_TIMES, file);
}

void LookUpLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, std::span<uint64_t> times)
{
    std::fill(times.begin(), times.end(), 0);
    LogonTimesFile file;
    if (!storage.ReadCacheFile(CacheKind::LOGON_TIMES, file) || CheckCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) != Result::SUCCESS)
        return;
    for (size_t index = 0; index < userIds.size() && index < times.size(); index++) {
        std::array<std::byte, LOGON_TIME_KEY_BYTES> entryKey;
        WriteLittleEndian<uint64_t>(entryKey, 0, userIds[index]);
        std::array<std::byte, LOGON_TIME_INDEX_BYTES> indexData;
        if (FindCacheEntry(CacheKind::LOGON_TIMES, hardDiskKey, file, entryKey, indexData, {}) == Result::SUCCESS)
            times[index] = ReadLittleEndian<uint64_t>(indexData, LOGON_TIME_OFFSET);
    }
}

// --- A user removed from the console

namespace {

// Frees the user's entry of one kind's file, whose entries are found by a user's id, and writes the file back when it
// held one.
ClearResult DeleteUserEntry(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, uint64_t userId)
{
    size_t size = GetCacheShape(kind).fileBytes;
    std::unique_ptr<std::byte[]> bytes(new (std::nothrow) std::byte[size]);
    if (bytes == nullptr)
        return ClearResult::OUT_OF_MEMORY;
    std::span<std::byte> file(bytes.get(), size);
    if (!storage.ReadCacheFile(kind, file))
        return ClearResult::SUCCESS;
    if (CheckCacheFile(kind, hardDiskKey, file) != Result::SUCCESS)
        return ClearResult::NOT_A_CACHE;
    std::array<std::byte, sizeof(uint64_t)> entryKey;
    WriteLittleEndian<uint64_t>(entryKey, 0, userId);
    Result deleted = DeleteCacheEntry(kind, hardDiskKey, file, entryKey);
    if (deleted == Result::MISSING)
        return ClearResult::SUCCESS;
    if (deleted != Result::SUCCESS)
        return ClearResult::NOT_A_CACHE;
    return storage.WriteCacheFile(kind, file) ? ClearResult::SUCCESS : ClearResult::WRITE_FAILED;
}

}  // namespace

ClearResult DeleteUserEntries(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint64_t userId)
{
    static_assert(LOGON_TIME_KEY_BYTES == sizeof(uint64_t) && LIST_KEY_BYTES == sizeof(uint64_t));
    ClearResult result = ClearResult::SUCCESS;
    for (CacheKind kind : {CacheKind::LOGON_TIMES, CacheKind::FRIENDS_LIST, CacheKind::MUTED_USERS}) {
        ClearResult cleared = DeleteUserEntry(storage, kind, hardDiskKey, userId);
        if (result == ClearResult::SUCCESS)
            result = cleared;
    }
    return result;
}

}  // namespace xodk::online::ticket_cache
