// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory unit API: the units that are plugged in, their file systems and names, and their sectors. The kernel's
// FATX driver is mounted on a unit's kernel device (console/memory_units/devices.h) by opening its top folder; from then
// on a drive letter leads to it.

#include <xodk/console/memory_units.hpp>

#include "console/memory_units/devices.h"
#include "console/memory_units/usb_storage.h"
#include "runtime/kernel/kernel.h"

#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <windows.h>
#include <xodk/console/storage.hpp>

namespace xodk::console::memory_units {

namespace {

// --- Mounted units

// The first unit number's drive letter. F: and G: are hard disk partitions.
constexpr char FIRST_DRIVE_LETTER = 'H';

// Held by every call that mounts, unmounts or changes a file system. Never taken by the hub walk or the worker.
std::mutex mountLock;

// The letter of each mounted unit, by number; 0 when it is not mounted.
std::atomic<char> driveLetters[MAX_UNITS] = {};

// A handle that is closed at the end of its scope.
class KernelHandle {
public:
    KernelHandle() = default;
    KernelHandle(const KernelHandle &) = delete;
    KernelHandle &operator=(const KernelHandle &) = delete;

    ~KernelHandle()
    {
        Close();
    }

    void Close()
    {
        if (handle != nullptr)
            NtClose(handle);
        handle = nullptr;
    }

    HANDLE handle = nullptr;
};

// Opens the top folder of the unit's file system ("\Device\MU_0\"), which mounts it.
NTSTATUS OpenTopFolder(size_t number, KernelHandle *folder)
{
    std::string path = GetDevicePath(number) + '\\';
    ANSI_STRING name;
    RtlInitAnsiString(&name, path.c_str());
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtOpenFile(&folder->handle, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attributes, &ioStatus, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status))
        folder->handle = nullptr;
    return status;
}

AccessResult ResultOf(NTSTATUS status)
{
    if (NT_SUCCESS(status))
        return AccessResult::SUCCESS;
    switch (static_cast<DWORD>(status)) {
    case STATUS_DEVICE_NOT_CONNECTED:
        return AccessResult::NOT_CONNECTED;
    case STATUS_IO_TIMEOUT:
        return AccessResult::TIMED_OUT;
    case STATUS_UNRECOGNIZED_VOLUME:
        return AccessResult::NOT_FORMATTED;
    case STATUS_INSUFFICIENT_RESOURCES:
    case STATUS_NO_MEMORY:
        return AccessResult::OUT_OF_MEMORY;
    default:
        return AccessResult::DEVICE_ERROR;
    }
}

// Whether the unit with id is still there with number: what a failure on it means.
AccessResult CheckConnected(size_t number, uint32_t id, AccessResult failure)
{
    MemoryUnit unit;
    return GetUnit(number, &unit) && unit.id == id ? failure : AccessResult::NOT_CONNECTED;
}

// Has the kernel mount the unit's file system, and leaves its top folder open. The caller holds mountLock.
AccessResult MountVolume(size_t number, uint32_t id, KernelHandle *folder)
{
    NTSTATUS status = OpenTopFolder(number, folder);
    if (NT_SUCCESS(status))
        return AccessResult::SUCCESS;
    AccessResult result = ResultOf(status);
    // The kernel calls a unit whose first sectors it could not read unrecognized as well: a title that offers to format
    // it must not take the one for the other.
    if (result == AccessResult::NOT_FORMATTED) {
        std::array<uint8_t, SECTOR_BYTES> sector;
        AccessResult read = RequestRead(number, id, 0, 1, sector.data());
        if (read != AccessResult::SUCCESS)
            result = read;
    }
    return CheckConnected(number, id, result);
}

void ForgetDriveLetter(size_t number)
{
    if (driveLetters[number] == 0)
        return;
    static_cast<void>(storage::UnmountDrive(driveLetters[number]));
    driveLetters[number] = 0;
}

// Dismounts the volume on a device by the device's name, which works without the unit and with files open.
NTSTATUS DismountVolume(size_t number)
{
    std::string path = GetDevicePath(number);
    ANSI_STRING name;
    RtlInitAnsiString(&name, path.c_str());
    return IoDismountVolumeByName(&name);
}

// The hub walk's word that a unit was pulled out: its file system is dismounted later, by the next call, because a
// thread in a file call may hold the file system's lock until the walk is over.
void UnitWasRemoved(size_t number)
{
    CloseDevice(number);
}

// Dismounts what units that were pulled out left behind. Files still open on them fail from then on. The caller holds
// mountLock.
void ReleaseRemovedUnits()
{
    for (size_t number = 0; number < MAX_UNITS; number++) {
        if (!IsDeviceClosed(number))
            continue;
        ForgetDriveLetter(number);
        if (!HasMountedVolume(number) || NT_SUCCESS(DismountVolume(number)))
            OpenDevice(number);
    }
}

// The number of the unit with id, ready for a file system call. The caller holds mountLock.
bool FindReadyUnit(uint32_t id, size_t *number)
{
    ReleaseRemovedUnits();
    return FindUnitNumber(id, number) && !IsDeviceClosed(*number);
}

// Closes the unit's file system, mounted or raw, and takes its letter away. Files still open on it fail from then on.
AccessResult Dismount(size_t number)
{
    if (HasMountedVolume(number)) {
        NTSTATUS status = DismountVolume(number);
        if (!NT_SUCCESS(status))
            return ResultOf(status);
    }
    ForgetDriveLetter(number);
    return AccessResult::SUCCESS;
}

// --- Names

// Where the volume's first sectors hold its name: UTF-16, ended by a zero.
constexpr uint32_t NAME_OFFSET = 0x10;
constexpr size_t NAME_FIELD_CHARACTERS = UNIT_NAME_CHARACTERS + 1;
using NameField = std::array<char16_t, NAME_FIELD_CHARACTERS>;

static_assert(sizeof(NameField) == 0x40);
static_assert(NAME_OFFSET + sizeof(NameField) <= SECTOR_BYTES);

// Reads or writes the name field through the kernel: control is FSCTL_READ_VOLUME_METADATA or
// FSCTL_WRITE_VOLUME_METADATA. The caller holds mountLock.
AccessResult AccessNameField(size_t number, uint32_t id, ULONG control, NameField *field)
{
    KernelHandle folder;
    AccessResult opened = MountVolume(number, id, &folder);
    if (opened != AccessResult::SUCCESS)
        return opened;
    VOLUME_METADATA_ACCESS access = {NAME_OFFSET, sizeof(NameField), field->data()};
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtFsControlFile(folder.handle, nullptr, nullptr, nullptr, &ioStatus, control, &access, sizeof(access), nullptr, 0);
    if (static_cast<DWORD>(status) != STATUS_INVALID_DEVICE_REQUEST)
        return NT_SUCCESS(status) ? AccessResult::SUCCESS : CheckConnected(number, id, ResultOf(status));
    // A kernel without the control: the field is in the unit's first sector, which the file system itself only reads
    // when it is mounted.
    std::array<uint8_t, SECTOR_BYTES> sector;
    AccessResult result = RequestRead(number, id, 0, 1, sector.data());
    if (result != AccessResult::SUCCESS)
        return result;
    if (control == FSCTL_READ_VOLUME_METADATA) {
        std::memcpy(field->data(), sector.data() + NAME_OFFSET, sizeof(NameField));
        return AccessResult::SUCCESS;
    }
    std::memcpy(sector.data() + NAME_OFFSET, field->data(), sizeof(NameField));
    return RequestWrite(number, id, 0, 1, sector.data());
}

}  // namespace

// --- The API

const char *DescribeAccessResult(AccessResult result)
{
    switch (result) {
    case AccessResult::SUCCESS:
        return "done";
    case AccessResult::NOT_CONNECTED:
        return "the memory unit is not connected";
    case AccessResult::OUT_OF_RANGE:
        return "past the end of the memory unit";
    case AccessResult::DEVICE_ERROR:
        return "the memory unit reported an error";
    case AccessResult::TIMED_OUT:
        return "the memory unit did not answer";
    case AccessResult::OUT_OF_MEMORY:
        return "out of memory";
    case AccessResult::NOT_FORMATTED:
        return "the memory unit is not formatted";
    case AccessResult::IN_USE:
        return "the memory unit is in use";
    case AccessResult::NO_DRIVE_LETTER:
        return "the memory unit's drive letter is taken";
    case AccessResult::INVALID_NAME:
        return "the name is too long or not UTF-8";
    }
    return "unknown result";
}

bool Start()
{
    std::lock_guard lock(mountLock);
    if (!CreateDevices())
        return false;
    RegisterStorageDriver(UnitWasRemoved);
    return true;
}

std::vector<MemoryUnit> ListMemoryUnits()
{
    {
        // Another thread that mounts or formats a unit is not waited for.
        std::unique_lock lock(mountLock, std::try_to_lock);
        if (lock.owns_lock())
            ReleaseRemovedUnits();
    }
    std::vector<MemoryUnit> list;
    for (size_t number = 0; number < MAX_UNITS; number++) {
        MemoryUnit unit;
        if (!GetUnit(number, &unit))
            continue;
        // A letter of a closed device is the last unit's.
        unit.driveLetter = IsDeviceClosed(number) ? '\0' : driveLetters[number].load();
        list.push_back(unit);
    }
    return list;
}

AccessResult MountMemoryUnit(uint32_t unitId, char *driveLetter)
{
    *driveLetter = 0;
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    if (driveLetters[number] == 0) {
        KernelHandle folder;
        AccessResult result = MountVolume(number, unitId, &folder);
        if (result != AccessResult::SUCCESS)
            return result;
        char letter = static_cast<char>(FIRST_DRIVE_LETTER + number);
        if (storage::IsDriveMounted(letter) || !storage::MountDrive(letter, (GetDevicePath(number) + '\\').c_str()))
            return AccessResult::NO_DRIVE_LETTER;
        driveLetters[number] = letter;
    }
    *driveLetter = driveLetters[number];
    return AccessResult::SUCCESS;
}

AccessResult UnmountMemoryUnit(uint32_t unitId)
{
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    AccessResult result = Dismount(number);
    if (result == AccessResult::SUCCESS)
        result = RequestFlush(number, unitId);
    return result == AccessResult::SUCCESS ? result : CheckConnected(number, unitId, result);
}

AccessResult FormatMemoryUnit(uint32_t unitId)
{
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    AccessResult result = Dismount(number);
    if (result == AccessResult::SUCCESS && !storage::FormatFATXVolume(GetDevicePath(number).c_str(), storage::DEFAULT_CLUSTER_BYTES))
        result = AccessResult::DEVICE_ERROR;
    if (result == AccessResult::SUCCESS)
        result = RequestFlush(number, unitId);
    return result == AccessResult::SUCCESS ? result : CheckConnected(number, unitId, result);
}

AccessResult ReadUnitName(uint32_t unitId, std::string *name)
{
    name->clear();
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    NameField field{};
    AccessResult result = AccessNameField(number, unitId, FSCTL_READ_VOLUME_METADATA, &field);
    // Some formatters fill the field with 0xFF; the dashboard's starts it with a zero.
    if (result != AccessResult::SUCCESS || field[0] == 0xFFFF)
        return result;
    int characters = 0;
    while (characters < static_cast<int>(UNIT_NAME_CHARACTERS) && field[characters] != 0)
        characters++;
    char text[UNIT_NAME_CHARACTERS * 3];
    int bytes = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t *>(field.data()), characters, text, sizeof(text), nullptr, nullptr);
    name->assign(text, static_cast<size_t>(bytes));
    return result;
}

AccessResult WriteUnitName(uint32_t unitId, std::string_view name)
{
    NameField field{};
    if (!name.empty() && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()),
                                             reinterpret_cast<wchar_t *>(field.data()), static_cast<int>(UNIT_NAME_CHARACTERS)) == 0)
        return AccessResult::INVALID_NAME;
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    return AccessNameField(number, unitId, FSCTL_WRITE_VOLUME_METADATA, &field);
}

AccessResult ReadCapacity(uint32_t unitId, uint32_t *sectorCount)
{
    *sectorCount = 0;
    size_t number;
    return FindUnitNumber(unitId, &number) ? RequestCapacity(number, unitId, sectorCount) : AccessResult::NOT_CONNECTED;
}

AccessResult ReadSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    size_t number;
    return FindUnitNumber(unitId, &number) ? RequestRead(number, unitId, firstSector, sectorCount, buffer) : AccessResult::NOT_CONNECTED;
}

AccessResult WriteSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, const void *buffer)
{
    std::lock_guard lock(mountLock);
    size_t number;
    if (!FindReadyUnit(unitId, &number))
        return AccessResult::NOT_CONNECTED;
    if (driveLetters[number] != 0)
        return AccessResult::IN_USE;
    // The kernel may still have the file system from ReadUnitName, with parts of it cached.
    AccessResult result = Dismount(number);
    return result == AccessResult::SUCCESS ? RequestWrite(number, unitId, firstSector, sectorCount, buffer) : CheckConnected(number, unitId, result);
}

}  // namespace xodk::console::memory_units
