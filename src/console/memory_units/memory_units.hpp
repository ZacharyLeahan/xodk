// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Memory units: the cards in a controller's slots, and other USB mass-storage devices the console sees on its ports.
// A mounted unit has a drive letter (H: to O:), and its files are used with the ordinary file calls: fopen,
// std::fstream, storage::ListDirectory, storage::GetDriveSpace, saves::OpenSave. The kernel's own FATX driver does the
// file system work. The C API is <xodk/console/memory_units.h>.
//
//     xodk::input::usb::Start();
//     xodk::console::memory_units::Start();
//     ... each frame: xodk::input::usb::PollHubs(); units = xodk::console::memory_units::ListMemoryUnits();
//     ... when the player picks a unit:
//     char drive = 0;
//     if (memory_units::MountMemoryUnit(unit.id, &drive) == memory_units::AccessResult::SUCCESS)
//         saves::OpenSave("Profile", &folder, drive);
//     ... when done: memory_units::UnmountMemoryUnit(unit.id);
//
// ListMemoryUnits is for every frame. The other calls, and every file call on a unit, wait for the unit: make them when
// the title can wait, or on another thread, never from a callback of the USB host.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xodk::console::memory_units {

// The size of a unit's sectors: memory units have 512-byte sectors, and units with other sizes are not taken.
inline constexpr uint32_t SECTOR_BYTES = 512;

// The units kept at once, two for each controller port; more are not taken until one goes.
inline constexpr size_t MAX_UNITS = 8;

// The longest name of a unit, in UTF-16 units.
inline constexpr size_t UNIT_NAME_CHARACTERS = 31;

// A connected unit.
struct MemoryUnit {
    uint32_t id;           // names the unit in the calls below while it stays connected; a unit plugged in again gets a new one
    int port;              // the controller port on the front (1 to 4), 0 when it cannot be told
    char slot;             // 'A' or 'B' for a controller's slots, 0 for a unit on another hub port
    char driveLetter;      // 'H' to 'O' while it is mounted, else 0
    uint32_t sectorCount;  // the unit's size in SECTOR_BYTES sectors; 0 until it is known (ReadCapacity, or any access)
    uint16_t vendorId;     // USB vendor and product
    uint16_t productId;
};

enum class AccessResult : uint32_t {
    SUCCESS = 0,
    NOT_CONNECTED = 1,    // no unit with this id (it was pulled out)
    OUT_OF_RANGE = 2,     // past the unit's last sector
    DEVICE_ERROR = 3,     // the unit reported an error, or the transfer failed
    TIMED_OUT = 4,        // the unit did not answer in time
    OUT_OF_MEMORY = 5,    // no memory for the transfer, or Start failed
    NOT_FORMATTED = 6,    // the unit has no file system the kernel knows
    IN_USE = 7,           // the unit is mounted
    NO_DRIVE_LETTER = 8,  // its drive letter is taken
    INVALID_NAME = 9,     // the name is longer than UNIT_NAME_CHARACTERS, or not UTF-8
};

[[nodiscard]] const char *DescribeAccessResult(AccessResult result);

// Makes the kernel devices for the units (\Device\MU_0 to \Device\MU_7) and registers the driver with the USB host.
// Call after input::usb::Start and before the hubs are first walked: a unit found by a walk before Start is not seen
// until it is plugged in again. Again after usb::Stop and usb::Start. False when a device could not be made.
bool Start();

// The units connected now, by port and slot. Sends nothing to the units: a unit whose size is not known yet is listed
// with sectorCount 0. The first call after a mounted unit was pulled out also takes its drive letter away.
[[nodiscard]] std::vector<MemoryUnit> ListMemoryUnits();

// --- The unit's files

// Mounts the unit's file system and gives its drive letter: H: for port 1 slot A, I: for slot B, and so on to O:. A unit
// that is mounted keeps its letter. NOT_FORMATTED for one that FormatMemoryUnit can make usable.
[[nodiscard]] AccessResult MountMemoryUnit(uint32_t unitId, char *driveLetter);

// Takes the drive letter away and closes the file system. Close the unit's files first: one that is still open fails
// from then on, and what its FILE had not written yet is lost. Then has the unit write out what it caches itself: XODK
// and the kernel hold no writes back, but some USB sticks do, and lose them when they are pulled out without this. With
// NOT_CONNECTED or TIMED_OUT the unit is unmounted, and its last writes may be lost.
[[nodiscard]] AccessResult UnmountMemoryUnit(uint32_t unitId);

// Formats the unit as the dashboard does (FATX, 16 KiB clusters). Everything on it is lost: ask the player first.
// Unmounts it first (UnmountMemoryUnit); mount it afterwards. Only a unit that MountMemoryUnit called NOT_FORMATTED has
// no file system: any other result is about the unit, not about what is on it.
[[nodiscard]] AccessResult FormatMemoryUnit(uint32_t unitId);

// The unit's name, as the dashboard shows it, in UTF-8; empty for a unit without one. Mounted or not.
[[nodiscard]] AccessResult ReadUnitName(uint32_t unitId, std::string *name);
[[nodiscard]] AccessResult WriteUnitName(uint32_t unitId, std::string_view name);

// --- The unit's sectors

// The unit's size in SECTOR_BYTES sectors: asks the unit when it is not known yet.
[[nodiscard]] AccessResult ReadCapacity(uint32_t unitId, uint32_t *sectorCount);

// Reads sectorCount sectors from firstSector into buffer (sectorCount * SECTOR_BYTES bytes).
[[nodiscard]] AccessResult ReadSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, void *buffer);

// Writes sectorCount sectors from buffer at firstSector; IN_USE while the unit is mounted. Nothing checks them against
// the unit's file system. Memory units are flash and erase whole blocks (8 KiB, or what the unit says): a write that covers
// part of a block reads the block's other sectors first and writes them with it.
[[nodiscard]] AccessResult WriteSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, const void *buffer);

}  // namespace xodk::console::memory_units
