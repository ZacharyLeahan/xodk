// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory units on the USB host: which are plugged in, and reading and writing their sectors. The transfers are for
// the memory unit worker (console/memory_units/devices.h), one at a time.

#pragma once

#include <cstddef>
#include <cstdint>
#include <xodk/console/memory_units.hpp>

namespace xodk::console::memory_units {

// Called when the unit with this number was pulled out, on the thread that walks the hubs.
using UnitRemoved = void (*)(size_t number);

// Registers the driver with the USB host.
void RegisterStorageDriver(UnitRemoved removed);

// Takes the memory the transfers go through, once. False when there is none.
[[nodiscard]] bool AllocateTransferMemory();

// The unit with a number, 0 to MAX_UNITS - 1: 2 * (port - 1) for slot A, one more for slot B; a unit on another hub
// port takes a free number. False when none is plugged in there. driveLetter is left 0.
[[nodiscard]] bool GetUnit(size_t number, MemoryUnit *unit);

// The number of the unit with an id. False when it is not plugged in.
[[nodiscard]] bool FindUnitNumber(uint32_t id, size_t *number);

// The rest is the worker's.

// What READ CAPACITY says of a unit, in sectors: its size and what it erases at once.
struct UnitSize {
    uint32_t sectorCount;
    uint32_t eraseSectors;
};

// Reads the unit's size when it is not known yet. The unit with number has to have the id; an id of 0 stands for
// whichever unit is plugged in there.
[[nodiscard]] AccessResult PrepareUnit(size_t number, uint32_t id, UnitSize *size);

// Reads or writes sectorCount sectors. Given up when the unit has moved no data for 5 seconds.
[[nodiscard]] AccessResult ReadUnitSectors(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, void *buffer);
[[nodiscard]] AccessResult WriteUnitSectors(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, const void *buffer);

// Has the unit write out what it still holds in a cache of its own, when it was written since the last time. SUCCESS too
// for a unit that refuses the command: many do not know it.
[[nodiscard]] AccessResult FlushUnit(size_t number, uint32_t id);

}  // namespace xodk::console::memory_units
