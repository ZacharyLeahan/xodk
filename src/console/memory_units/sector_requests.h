// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The arithmetic of a memory unit's requests, without the hardware (tests/memory_units_host): which requests of the
// file system are valid, and which commands a write is sent as.

#pragma once

#include <algorithm>
#include <cstdint>

namespace xodk::console::memory_units {

// The sector the kernel's file system counts in on a memory unit. FATX stores a cluster's size in these, so every
// console's units agree on it, although the units' own sectors have 512 bytes.
inline constexpr uint32_t FILE_SYSTEM_SECTOR_BYTES = 4096;

// The most sectors one command moves.
inline constexpr uint32_t MAX_COMMAND_SECTORS = 32;

// What a unit's flash erases at once, in sectors. A write erases every block it touches, and the sectors of such a block
// that the command does not carry read back erased (0xFF; seen on Microsoft's 8 MB unit). A unit says its own size in the
// answer to READ CAPACITY; 8 KiB when it does not.
inline constexpr uint32_t DEFAULT_ERASE_SECTORS = 16;
inline constexpr uint32_t MAX_ERASE_SECTORS = MAX_COMMAND_SECTORS;

// The sector and erase block sizes in READ CAPACITY(10)'s block length: a memory unit puts the sectors in an erase block
// into the upper 16 bits, which other units leave 0. False for sizes that are not supported.
[[nodiscard]] constexpr bool ReadBlockLength(uint32_t blockLength, uint32_t *eraseSectors)
{
    *eraseSectors = blockLength >> 16 != 0 ? blockLength >> 16 : DEFAULT_ERASE_SECTORS;
    return (blockLength & 0xFFFF) == 512 && *eraseSectors <= MAX_ERASE_SECTORS && *eraseSectors % (FILE_SYSTEM_SECTOR_BYTES / 512) == 0;
}

// The bytes of a unit of sectorCount 512-byte sectors that the file system can use: whole file system sectors.
[[nodiscard]] constexpr uint64_t GetVolumeBytes(uint32_t sectorCount)
{
    return uint64_t{sectorCount} * 512 / FILE_SYSTEM_SECTOR_BYTES * FILE_SYSTEM_SECTOR_BYTES;
}

// Whether a transfer of length bytes at offset is whole file system sectors inside a volume of volumeBytes.
[[nodiscard]] constexpr bool IsValidTransfer(int64_t offset, uint32_t length, uint64_t volumeBytes)
{
    if (offset < 0 || offset % FILE_SYSTEM_SECTOR_BYTES != 0 || length % FILE_SYSTEM_SECTOR_BYTES != 0)
        return false;
    auto start = static_cast<uint64_t>(offset);
    return start <= volumeBytes && length <= volumeBytes - start;
}

// One write command: commandSectors sectors from commandFirst, of which dataSectors from dataOffset on are the
// caller's. The others, if any, are read from the unit first.
struct WriteCommand {
    uint32_t commandFirst;
    uint32_t commandSectors;
    uint32_t dataOffset;
    uint32_t dataSectors;

    [[nodiscard]] constexpr bool NeedsRead() const
    {
        return dataSectors != commandSectors;
    }
};

// The next command of a write of sectorCount sectors (at least 1) from firstSector, on a unit of unitSectors that
// erases eraseSectors at once: whole erase blocks of the caller's data where there are any, else the one block the write
// starts in.
[[nodiscard]] constexpr WriteCommand NextWriteCommand(uint32_t firstSector, uint32_t sectorCount, uint32_t unitSectors, uint32_t eraseSectors)
{
    uint32_t offset = firstSector % eraseSectors;
    if (offset == 0 && sectorCount >= eraseSectors) {
        uint32_t sectors = std::min(sectorCount, MAX_COMMAND_SECTORS) / eraseSectors * eraseSectors;
        return WriteCommand{firstSector, sectors, 0, sectors};
    }
    uint32_t blockFirst = firstSector - offset;
    uint32_t blockSectors = std::min(eraseSectors, unitSectors - blockFirst);
    return WriteCommand{blockFirst, blockSectors, offset, std::min(sectorCount, blockSectors - offset)};
}

}  // namespace xodk::console::memory_units
