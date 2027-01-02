// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The arithmetic of memory unit requests (src/console/memory_units/sector_requests.h) on the build machine: which
// sizes and requests are valid, and that the commands a write is split into carry every sector once, never
// leave an erase block partly written and stay on the unit. The writes run against a simulated unit that erases whole
// blocks, as the flash of a real one does.

#include "console/memory_units/sector_requests.h"

#include <cstdio>
#include <vector>

using namespace xodk::console::memory_units;

namespace {

int passed = 0;
int failed = 0;

void Check(bool condition, const char *what)
{
    (condition ? passed : failed)++;
    std::printf("memory_units_host: %s %s\n", condition ? "PASS" : "FAIL", what);
}

void CheckBlockLengths()
{
    uint32_t eraseSectors = 0;
    Check(ReadBlockLength(512, &eraseSectors) && eraseSectors == 16, "a unit that does not give its erase blocks has 8 KiB ones");
    Check(ReadBlockLength((32 << 16) | 512, &eraseSectors) && eraseSectors == 32, "a unit with 16 KiB erase blocks");
    Check(ReadBlockLength((8 << 16) | 512, &eraseSectors) && eraseSectors == 8, "a unit with 4 KiB erase blocks");
    Check(!ReadBlockLength(4096, &eraseSectors), "sectors of 4096 bytes");
    Check(!ReadBlockLength((64 << 16) | 512, &eraseSectors), "erase blocks larger than a command");
    Check(!ReadBlockLength((4 << 16) | 512, &eraseSectors), "erase blocks smaller than a file system sector");
}

void CheckTransfers()
{
    constexpr uint64_t VOLUME = 8 * 1024 * 1024;
    Check(GetVolumeBytes(16384) == VOLUME, "an 8 MB unit's volume");
    Check(GetVolumeBytes(16391) == VOLUME, "a unit's last partial file system sector is left out");
    Check(GetVolumeBytes(7) == 0, "a unit smaller than one");
    Check(GetVolumeBytes(UINT32_MAX) == uint64_t{UINT32_MAX} / 8 * 4096, "a 2 TB unit's volume does not wrap");
    Check(IsValidTransfer(0, 4096, VOLUME), "the first sector");
    Check(IsValidTransfer(VOLUME - 4096, 4096, VOLUME), "the last sector");
    Check(IsValidTransfer(VOLUME, 0, VOLUME), "nothing at the end");
    Check(!IsValidTransfer(VOLUME, 4096, VOLUME), "past the end");
    Check(!IsValidTransfer(VOLUME - 4096, 8192, VOLUME), "over the end");
    Check(!IsValidTransfer(-4096, 4096, VOLUME), "before the start");
    Check(!IsValidTransfer(512, 4096, VOLUME), "an offset inside a sector");
    Check(!IsValidTransfer(0, 512, VOLUME), "a length of part of a sector");
    Check(!IsValidTransfer(INT64_MAX / 4096 * 4096, 4096, VOLUME), "an offset near the largest number");
}

// Writes count sectors from first on a simulated unit of unitSectors. Every sector starts as 1; the write's are 2; what
// a command erases without carrying it becomes 0. Returns whether exactly the write's sectors changed.
bool RunWrite(uint32_t first, uint32_t count, uint32_t unitSectors, uint32_t eraseSectors, int *commands)
{
    std::vector<int> unit(unitSectors, 1);
    std::vector<int> wanted = unit;
    for (uint32_t sector = first; sector < first + count; sector++)
        wanted[sector] = 2;
    *commands = 0;
    while (count > 0) {
        WriteCommand command = NextWriteCommand(first, count, unitSectors, eraseSectors);
        uint32_t end = command.commandFirst + command.commandSectors;
        bool inside = command.commandSectors > 0 && command.commandSectors <= MAX_COMMAND_SECTORS && end <= unitSectors;
        bool atFirst = command.commandFirst + command.dataOffset == first && command.dataSectors > 0;
        if (!inside || !atFirst || command.dataSectors > count || command.dataOffset + command.dataSectors > command.commandSectors)
            return false;
        std::vector<int> buffer(command.commandSectors, 0);
        if (command.NeedsRead())
            buffer.assign(unit.begin() + command.commandFirst, unit.begin() + end);
        for (uint32_t index = 0; index < command.dataSectors; index++)
            buffer[command.dataOffset + index] = 2;
        for (uint32_t sector = command.commandFirst / eraseSectors * eraseSectors; sector < unitSectors && sector < end; sector++)
            unit[sector] = 0;
        for (uint32_t sector = end; sector < unitSectors && sector % eraseSectors != 0; sector++)
            unit[sector] = 0;
        for (uint32_t index = 0; index < command.commandSectors; index++)
            unit[command.commandFirst + index] = buffer[index];
        first += command.dataSectors;
        count -= command.dataSectors;
        (*commands)++;
    }
    return unit == wanted;
}

void CheckWrites()
{
    constexpr uint32_t UNIT_SECTORS = MAX_ERASE_SECTORS * 4 + 4; // ends inside an erase block
    constexpr uint32_t ERASE = DEFAULT_ERASE_SECTORS;
    int commands = 0;
    bool all = true;
    for (uint32_t eraseSectors = 8; eraseSectors <= MAX_ERASE_SECTORS && all; eraseSectors += 8) {
        for (uint32_t first = 0; first < UNIT_SECTORS && all; first++) {
            for (uint32_t count = 1; count <= UNIT_SECTORS - first && all; count++) {
                all = RunWrite(first, count, UNIT_SECTORS, eraseSectors, &commands);
                if (!all)
                    std::printf("memory_units_host: %u sectors from %u, erase blocks of %u\n", count, first, eraseSectors);
            }
        }
    }
    Check(all, "every write of a small unit changes its own sectors only");
    Check(RunWrite(0, MAX_COMMAND_SECTORS, UNIT_SECTORS, ERASE, &commands) && commands == 1, "a full aligned command is sent as one");
    Check(!NextWriteCommand(16, MAX_COMMAND_SECTORS, UNIT_SECTORS, ERASE).NeedsRead(), "a cluster at 8 KiB reads nothing first");
    Check(NextWriteCommand(3, 1, UNIT_SECTORS, ERASE).NeedsRead(), "a single sector reads its erase block first");
}

}  // namespace

int main()
{
    CheckBlockLengths();
    CheckTransfers();
    CheckWrites();
    std::printf("memory_units_host: done, %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
