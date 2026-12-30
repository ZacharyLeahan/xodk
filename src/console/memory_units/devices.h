// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The kernel devices of the memory units, \Device\MU_0 to \Device\MU_7: one for each unit number (usb_storage.h),
// there from Start until the title ends, with or without a unit. The kernel mounts its FATX driver on them and sends
// them the file system's requests, which one worker thread carries out in turn, together with the API's own.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <xodk/console/memory_units.hpp>

namespace xodk::console::memory_units {

// Makes the devices and starts the worker, once. False when that failed; a later call tries again.
[[nodiscard]] bool CreateDevices();

// The device's kernel path, "\Device\MU_0".
[[nodiscard]] std::string GetDevicePath(size_t number);

// Whether the kernel has a file system mounted on the device.
[[nodiscard]] bool HasMountedVolume(size_t number);

// Closes the device to the kernel's requests, or opens it again. A unit that was pulled out leaves its file system
// mounted, with folders and cluster table cached: its device stays closed until that is dismounted, or the next unit
// in the slot would be written with them. Any thread.
void CloseDevice(size_t number);
void OpenDevice(size_t number);
[[nodiscard]] bool IsDeviceClosed(size_t number);

// Has the worker read the unit's size, or read or write its sectors, and waits for it. Not from the worker.
[[nodiscard]] AccessResult RequestCapacity(size_t number, uint32_t id, uint32_t *sectorCount);
[[nodiscard]] AccessResult RequestRead(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, void *buffer);
[[nodiscard]] AccessResult RequestWrite(size_t number, uint32_t id, uint32_t firstSector, uint32_t sectorCount, const void *buffer);

// Has the worker flush the unit's own cache (FlushUnit), after the requests already waiting.
[[nodiscard]] AccessResult RequestFlush(size_t number, uint32_t id);

}  // namespace xodk::console::memory_units
