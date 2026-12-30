// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/console/memory_units.hpp>: memory units. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <xodk/console/storage.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_MEMORY_UNIT_SECTOR_BYTES 512
#define XODK_MEMORY_UNIT_MAX_UNITS 8

#define XODK_MEMORY_UNIT_NAME_CHARACTERS 31

// A connected unit (xodk::console::memory_units::MemoryUnit): slot is 'A', 'B' or 0; drive_letter is 0 while it is not
// mounted; sector_count is 0 until the unit's size is known (xodk_memory_unit_read_capacity, or any access).
typedef struct xodk_memory_unit {
    uint32_t id;
    int port;
    char slot;
    char drive_letter;
    uint32_t sector_count;
    uint16_t vendor_id;
    uint16_t product_id;
} xodk_memory_unit;

typedef enum xodk_memory_unit_access_result {
    XODK_MEMORY_UNIT_ACCESS_SUCCESS = 0,
    XODK_MEMORY_UNIT_ACCESS_NOT_CONNECTED = 1,
    XODK_MEMORY_UNIT_ACCESS_OUT_OF_RANGE = 2,
    XODK_MEMORY_UNIT_ACCESS_DEVICE_ERROR = 3,
    XODK_MEMORY_UNIT_ACCESS_TIMED_OUT = 4,
    XODK_MEMORY_UNIT_ACCESS_OUT_OF_MEMORY = 5,
    XODK_MEMORY_UNIT_ACCESS_NOT_FORMATTED = 6,
    XODK_MEMORY_UNIT_ACCESS_IN_USE = 7,
    XODK_MEMORY_UNIT_ACCESS_NO_DRIVE_LETTER = 8,
    XODK_MEMORY_UNIT_ACCESS_INVALID_NAME = 9,
} xodk_memory_unit_access_result;

const char *xodk_memory_unit_describe_access_result(xodk_memory_unit_access_result result);
bool xodk_memory_units_start(void);
// Writes up to capacity connected units into units; returns how many there are (which may be more than capacity). Sends
// nothing to the units: for every frame. The calls below, and file calls on a unit, wait for the unit.
size_t xodk_memory_units_list(xodk_memory_unit *units, size_t capacity);

// Mounts the unit's file system and sets *drive_letter ('H' to 'O'): its files are then used with fopen and the rest.
xodk_memory_unit_access_result xodk_memory_unit_mount(uint32_t unit_id, char *drive_letter);
xodk_memory_unit_access_result xodk_memory_unit_unmount(uint32_t unit_id);
// Everything on the unit is lost.
xodk_memory_unit_access_result xodk_memory_unit_format(uint32_t unit_id);
// The unit's name goes to name in UTF-8 (size bytes, with its terminator), cut when it does not fit.
xodk_memory_unit_access_result xodk_memory_unit_read_name(uint32_t unit_id, char *name, size_t size);
xodk_memory_unit_access_result xodk_memory_unit_write_name(uint32_t unit_id, const char *name);

// Sets *sector_count to the unit's size, asking the unit when it is not known yet.
xodk_memory_unit_access_result xodk_memory_unit_read_capacity(uint32_t unit_id, uint32_t *sector_count);
xodk_memory_unit_access_result xodk_memory_unit_read_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count, void *buffer);
// Raw writes, refused while the unit is mounted (IN_USE): nothing checks them against its file system.
xodk_memory_unit_access_result xodk_memory_unit_write_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count,
                                                              const void *buffer);

#ifdef __cplusplus
}
#endif
