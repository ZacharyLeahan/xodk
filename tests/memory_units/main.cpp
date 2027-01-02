// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory unit API (src/console/memory_units), driven by tests/memory_units/run_memory_units_test.py in xemu:
//   - the test's unit (make_unit_image.py) is found and its sectors are read, written and put back;
//   - it is mounted: its folders list, a 1 MB file in scattered clusters reads back, files, folders and a save are
//     written, renamed and deleted while another thread walks the hubs, and are there after unmounting and mounting;
//   - raw writes are refused while it is mounted, and a file open across an unmount fails;
//   - it is pulled out while a file is read: the file calls fail, the hard disk works, and its drive letter goes;
//   - an unformatted unit is plugged in instead, formatted and written, and pulled out during a write.
// On a console, a unit that is not the test's is only mounted, listed and unmounted, and never written; the last
// steps are skipped when nobody changes the unit. Prints "memory_units: PASS/FAIL/SKIP ..." per check and
// "memory_units: done, N passed, M failed, K skipped"; "memory_units: pull the unit" and "memory_units: plug in an
// unformatted unit" ask for the change, "memory_units: pull the unit while it is written" for the last one.

#include "test_status.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <xodk/console/memory_units.hpp>
#include <xodk/console/saves.hpp>
#include <xodk/console/storage.hpp>
#include <xodk/input/usb.hpp>

using namespace xodk;
using namespace xodk::console;
namespace status = tests::status;

namespace {

// What make_unit_image.py puts on the unit: an 8 MB unit, and a 1 MB file of its byte pattern.
constexpr uint32_t UNIT_SECTORS = 8 * 1024 * 1024 / memory_units::SECTOR_BYTES;
constexpr size_t BIOS_BYTES = 1024 * 1024;
constexpr const char *README_TEXT = "A memory unit for XODK's tests.\r\n";
constexpr std::chrono::seconds WAIT_FOR_UNIT{20};
constexpr std::chrono::seconds WAIT_FOR_CHANGE{30};
// What the title writes, and run_memory_units_test.py looks for in the images afterwards.
constexpr size_t WRITTEN_BYTES = 300 * 1000;
constexpr const char *UNIT_NAME = "Prüfung 1";
constexpr const char *SAVE_NAME = "Slot 1";

int passed = 0;
int failed = 0;
int skipped = 0;

void Check(bool condition, const char *what, const std::string &detail = "")
{
    if (condition)
        passed++;
    else
        failed++;
    status::Report(condition ? status::Verdict::PASS : status::Verdict::FAIL, "memory_units: %s %s (%s)\n", condition ? "PASS" : "FAIL", what,
                   detail.c_str());
}

// The pattern make_unit_image.py fills the test file with.
uint8_t PatternByte(size_t index)
{
    return static_cast<uint8_t>(index * 7 + 3 + (index >> 12));
}

std::string Names(const std::vector<storage::DirectoryEntry> &entries)
{
    std::string names;
    for (const storage::DirectoryEntry &entry : entries)
        names += (names.empty() ? "" : ",") + entry.name + (entry.isDirectory ? "/" : "");
    return names;
}

// What each sector of got holds, in runs: "0-31 as wanted, 32-39 as before" (or "neither": not as wanted nor as before),
// and the first differing byte of the first sector that is not as wanted.
std::string DescribeSectors(const std::vector<uint8_t> &got, const std::vector<uint8_t> &wanted, const std::vector<uint8_t> &old)
{
    constexpr size_t SECTOR = memory_units::SECTOR_BYTES;
    std::string runs;
    std::string firstDifference;
    const char *runKind = nullptr;
    size_t runStart = 0;
    size_t sectors = got.size() / SECTOR;
    for (size_t sector = 0; sector <= sectors; sector++) {
        const char *kind = nullptr;
        if (sector < sectors) {
            auto at = [&](const std::vector<uint8_t> &data) {
                return data.begin() + static_cast<std::ptrdiff_t>(sector * SECTOR);
            };
            kind = std::equal(at(got), at(got) + SECTOR, at(wanted)) ? "as wanted" : std::equal(at(got), at(got) + SECTOR, at(old)) ? "as before" : "neither";
            if (kind != std::string("as wanted") && firstDifference.empty()) {
                for (size_t index = sector * SECTOR; index < (sector + 1) * SECTOR; index++) {
                    if (got[index] != wanted[index]) {
                        char text[96];
                        std::snprintf(text, sizeof(text), "; first difference at byte %zu: %02x, wanted %02x, before %02x", index, got[index], wanted[index],
                                      old[index]);
                        firstDifference = text;
                        break;
                    }
                }
            }
        }
        if (runKind != nullptr && (kind == nullptr || std::string(kind) != runKind)) {
            runs += (runs.empty() ? "" : ", ") + std::to_string(runStart) + (sector - 1 > runStart ? "-" + std::to_string(sector - 1) : "") + " " + runKind;
            runStart = sector;
        }
        if (runKind == nullptr || (kind != nullptr && std::string(kind) != runKind))
            runStart = sector;
        runKind = kind;
    }
    return "sectors " + runs + firstDifference;
}

bool WriteFile(const std::string &path, size_t bytes)
{
    std::vector<uint8_t> data(bytes);
    for (size_t index = 0; index < bytes; index++)
        data[index] = PatternByte(index);
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    bool written = std::fwrite(data.data(), 1, bytes, file) == bytes;
    return std::fclose(file) == 0 && written;
}

// Whether the file holds bytes of the pattern, and no more.
bool HoldsPattern(const std::string &path, size_t bytes)
{
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return false;
    std::vector<uint8_t> data(bytes + 1);
    size_t count = std::fread(data.data(), 1, data.size(), file);
    std::fclose(file);
    if (count != bytes)
        return false;
    for (size_t index = 0; index < bytes; index++) {
        if (data[index] != PatternByte(index))
            return false;
    }
    return true;
}

std::string ReadText(const std::string &path)
{
    std::string text;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return text;
    char buffer[128];
    text.assign(buffer, std::fread(buffer, 1, sizeof(buffer), file));
    std::fclose(file);
    return text;
}

unsigned long MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return static_cast<unsigned long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

void CheckResult(memory_units::AccessResult result, memory_units::AccessResult wanted, const char *what)
{
    Check(result == wanted, what, memory_units::DescribeAccessResult(result));
}

// Walks the hubs until done says so or the time is over.
bool WalkHubsUntil(std::chrono::seconds limit, const std::function<bool()> &done)
{
    auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < limit) {
        input::usb::PollHubs();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

// --- Sectors, on the test's unit before it is mounted

void CheckSectors(const memory_units::MemoryUnit &unit)
{
    // The last 40 sectors (more than one command's 32): written, read back, then put back.
    constexpr uint32_t COUNT = 40;
    uint32_t first = unit.sectorCount - COUNT;
    std::vector<uint8_t> original(COUNT * memory_units::SECTOR_BYTES);
    std::vector<uint8_t> written(original.size());
    std::vector<uint8_t> back(original.size());
    for (size_t index = 0; index < written.size(); index++)
        written[index] = static_cast<uint8_t>(index ^ 0x5A);
    memory_units::AccessResult result = memory_units::ReadSectors(unit.id, first, COUNT, original.data());
    Check(result == memory_units::AccessResult::SUCCESS, "reading the last sectors", memory_units::DescribeAccessResult(result));
    if (result != memory_units::AccessResult::SUCCESS)
        return;
    result = memory_units::WriteSectors(unit.id, first, COUNT, written.data());
    Check(result == memory_units::AccessResult::SUCCESS, "writing them", memory_units::DescribeAccessResult(result));
    result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
    Check(result == memory_units::AccessResult::SUCCESS && back == written, "they read back as written",
          std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, written, original));
    // One sector inside them: memory units erase whole blocks, so the sectors around it must survive the write.
    constexpr uint32_t ONE = 30;
    std::vector<uint8_t> expected = written;
    for (size_t index = 0; index < memory_units::SECTOR_BYTES; index++)
        expected[ONE * memory_units::SECTOR_BYTES + index] = static_cast<uint8_t>(index ^ 0xC3);
    result = memory_units::WriteSectors(unit.id, first + ONE, 1, expected.data() + ONE * memory_units::SECTOR_BYTES);
    if (result == memory_units::AccessResult::SUCCESS)
        result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
    Check(result == memory_units::AccessResult::SUCCESS && back == expected, "one sector written among them leaves the others",
          std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, expected, written));
    result = memory_units::WriteSectors(unit.id, first, COUNT, original.data());
    if (result == memory_units::AccessResult::SUCCESS)
        result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
    Check(result == memory_units::AccessResult::SUCCESS && back == original, "putting them back",
          std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, original, original));
    CheckResult(memory_units::ReadSectors(unit.id, unit.sectorCount - 1, 2, back.data()), memory_units::AccessResult::OUT_OF_RANGE, "a read past the end");
}

// --- Files

// Reads the files the test's unit came with.
void CheckImageFiles(const std::string &drive)
{
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = storage::ListDirectory((drive + "OMOS\\BIOS").c_str(), &entries);
    bool sized = entries.size() == 1 && entries[0].size == BIOS_BYTES;
    Check(listed == storage::ListResult::SUCCESS && Names(entries) == "test 1m.bin" && sized, "a nested folder", Names(entries));
    auto start = std::chrono::steady_clock::now();
    bool read = HoldsPattern(drive + "omos\\bios\\TEST 1M.BIN", BIOS_BYTES);
    Check(read, "a 1 MB file in scattered clusters reads back", std::to_string(MillisecondsSince(start)) + " ms");
    std::FILE *missing = std::fopen((drive + "OMOS\\missing.bin").c_str(), "rb");
    Check(missing == nullptr, "a missing file does not open");
    if (missing != nullptr)
        std::fclose(missing);
}

// Writes files, a folder and a save, with the hubs walked by another thread at the same time.
void CheckWriting(char letter)
{
    std::string drive = std::string{letter, ':', '\\'};
    std::optional<storage::DriveSpace> before = storage::GetDriveSpace(drive.c_str());
    Check(before && before->clusterBytes == 16 * 1024, "the unit's clusters", before ? std::to_string(before->clusterBytes) + " bytes" : "no answer");
    std::atomic<bool> stop{false};
    std::thread walker([&stop] {
        while (!stop) {
            input::usb::PollHubs();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto start = std::chrono::steady_clock::now();
    bool written = WriteFile(drive + "written.bin", WRITTEN_BYTES);
    Check(written, "a file is written", std::to_string(MillisecondsSince(start)) + " ms for " + std::to_string(WRITTEN_BYTES) + " bytes");
    Check(HoldsPattern(drive + "written.bin", WRITTEN_BYTES), "it reads back");
    std::string folder;
    saves::SaveResult opened = saves::OpenSave(SAVE_NAME, &folder, letter);
    Check(opened == saves::SaveResult::SUCCESS && folder.starts_with(drive), "a save is made on the unit",
          std::string(saves::DescribeSaveResult(opened)) + ", " + folder);
    Check(WriteFile(folder + "progress.bin", 20000), "a file in the save");
    Check(WriteFile(drive + "old.bin", 1000) && std::rename((drive + "old.bin").c_str(), (drive + "new.bin").c_str()) == 0, "a file is renamed");
    Check(HoldsPattern(drive + "new.bin", 1000) && ReadText(drive + "old.bin").empty(), "it has only the new name");
    Check(std::remove((drive + "new.bin").c_str()) == 0, "a file is deleted");
    stop = true;
    walker.join();
    std::vector<saves::Save> list;
    saves::SaveResult listed = saves::ListSaves(&list, letter);
    Check(listed == saves::SaveResult::SUCCESS && list.size() == 1 && list[0].name == SAVE_NAME, "the save is listed", std::to_string(list.size()) + " saves");
    std::optional<storage::DriveSpace> after = storage::GetDriveSpace(drive.c_str());
    Check(before && after && after->freeBytes + WRITTEN_BYTES <= before->freeBytes, "the free space went down",
          before && after ? std::to_string(before->freeBytes) + " to " + std::to_string(after->freeBytes) : "no answer");
}

// What a mounted unit refuses, and what is on it after it was unmounted and mounted again.
void CheckUnmounting(const memory_units::MemoryUnit &unit, char letter)
{
    std::string drive = std::string{letter, ':', '\\'};
    std::vector<uint8_t> sector(memory_units::SECTOR_BYTES);
    CheckResult(memory_units::ReadSectors(unit.id, 0, 1, sector.data()), memory_units::AccessResult::SUCCESS, "a raw read while it is mounted");
    CheckResult(memory_units::WriteSectors(unit.id, 0, 1, sector.data()), memory_units::AccessResult::IN_USE, "a raw write while it is mounted");
    CheckResult(memory_units::WriteUnitName(unit.id, UNIT_NAME), memory_units::AccessResult::SUCCESS, "naming it");
    CheckResult(memory_units::WriteUnitName(unit.id, std::string(memory_units::UNIT_NAME_CHARACTERS + 1, 'x')), memory_units::AccessResult::INVALID_NAME,
                "a name that is too long");
    std::FILE *open = std::fopen((drive + "written.bin").c_str(), "rb");
    Check(open != nullptr, "a file is opened");
    CheckResult(memory_units::UnmountMemoryUnit(unit.id), memory_units::AccessResult::SUCCESS, "unmounting it with a file open");
    if (open != nullptr) {
        Check(std::fread(sector.data(), 1, sector.size(), open) == 0, "the open file reads nothing more");
        std::fclose(open);
    }
    Check(!storage::IsDriveMounted(letter), "its drive letter is gone");
    std::string name;
    memory_units::AccessResult result = memory_units::ReadUnitName(unit.id, &name);
    Check(result == memory_units::AccessResult::SUCCESS && name == UNIT_NAME, "its name", name);
    char again = 0;
    CheckResult(memory_units::MountMemoryUnit(unit.id, &again), memory_units::AccessResult::SUCCESS, "mounting it again");
    Check(again == letter && HoldsPattern(drive + "written.bin", WRITTEN_BYTES), "what was written is there", std::string(1, again != 0 ? again : '-'));
}

// --- Pulling the unit out

// Reads a file until the unit is pulled out, then looks at what is left. False when nobody pulled it.
bool CheckRemoval(uint32_t id, char letter)
{
    std::string path = std::string{letter, ':', '\\'} + "OMOS\\BIOS\\test 1m.bin";
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return false;
    std::setvbuf(file, nullptr, _IONBF, 0);
    std::printf("memory_units: pull the unit\n");
    std::vector<uint8_t> data(64 * 1024);
    auto start = std::chrono::steady_clock::now();
    auto lastStart = start;
    bool readFailed = false;
    // Without a hub walk: the calls have to find out by themselves that the unit is gone.
    while (!readFailed && std::chrono::steady_clock::now() - start < WAIT_FOR_CHANGE) {
        lastStart = std::chrono::steady_clock::now();
        std::vector<uint8_t> sector(memory_units::SECTOR_BYTES);
        readFailed = memory_units::ReadSectors(id, 0, 1, sector.data()) != memory_units::AccessResult::SUCCESS;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!readFailed) {
        std::fclose(file);
        return false;
    }
    Check(MillisecondsSince(lastStart) < 4000, "a read of a pulled unit fails", std::to_string(MillisecondsSince(lastStart)) + " ms");
    start = std::chrono::steady_clock::now();
    size_t count = std::fread(data.data(), 1, data.size(), file);
    Check(count < data.size(), "a file read fails", std::to_string(count) + " bytes in " + std::to_string(MillisecondsSince(start)) + " ms");
    bool gone = WalkHubsUntil(WAIT_FOR_UNIT, [] {
        return memory_units::ListMemoryUnits().empty();
    });
    Check(gone, "the unit is no longer listed");
    Check(!storage::IsDriveMounted(letter), "a pulled unit's drive letter is gone");
    std::fclose(file);
    CheckResult(memory_units::MountMemoryUnit(id, &letter), memory_units::AccessResult::NOT_CONNECTED, "mounting a pulled unit");
    std::string folder;
    saves::SaveResult prepared = saves::PrepareTitleFolder(&folder);
    Check(prepared == saves::SaveResult::SUCCESS && WriteFile(folder + "after_removal.bin", 5000) && HoldsPattern(folder + "after_removal.bin", 5000),
          "the hard disk works", saves::DescribeSaveResult(prepared));
    return true;
}

// Formats, names and uses the unformatted unit that is plugged in next. False when none was.
bool CheckFormatting()
{
    std::printf("memory_units: plug in an unformatted unit\n");
    std::vector<memory_units::MemoryUnit> units;
    if (!WalkHubsUntil(WAIT_FOR_CHANGE, [&units] {
            units = memory_units::ListMemoryUnits();
            return !units.empty();
        }))
        return false;
    uint32_t id = units[0].id;
    char letter = 0;
    memory_units::AccessResult mounted = memory_units::MountMemoryUnit(id, &letter);
    CheckResult(mounted, memory_units::AccessResult::NOT_FORMATTED, "mounting an unformatted unit");
    // Never a unit that holds something.
    if (mounted != memory_units::AccessResult::NOT_FORMATTED)
        return true;
    auto start = std::chrono::steady_clock::now();
    memory_units::AccessResult formatted = memory_units::FormatMemoryUnit(id);
    Check(formatted == memory_units::AccessResult::SUCCESS, "formatting it",
          std::string(memory_units::DescribeAccessResult(formatted)) + " in " + std::to_string(MillisecondsSince(start)) + " ms");
    std::string name = "not read";
    memory_units::AccessResult named = memory_units::ReadUnitName(id, &name);
    Check(named == memory_units::AccessResult::SUCCESS && name.empty(), "a new unit has no name", name);
    CheckResult(memory_units::MountMemoryUnit(id, &letter), memory_units::AccessResult::SUCCESS, "mounting the formatted unit");
    std::string drive = std::string{letter, ':', '\\'};
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = storage::ListDirectory(drive.c_str(), &entries);
    Check(listed == storage::ListResult::SUCCESS && entries.empty(), "it is empty", Names(entries));
    Check(WriteFile(drive + "first.bin", WRITTEN_BYTES) && HoldsPattern(drive + "first.bin", WRITTEN_BYTES), "a file on it");
    CheckResult(memory_units::UnmountMemoryUnit(id), memory_units::AccessResult::SUCCESS, "unmounting the formatted unit");
    return true;
}

// Writes to the formatted unit until it is pulled out, with the hubs walked by another thread: the walk removes the unit
// while the worker has a transfer on it. False when nobody pulled it.
bool CheckRemovalWhileWriting()
{
    std::vector<memory_units::MemoryUnit> units = memory_units::ListMemoryUnits();
    char letter = 0;
    if (units.empty() || memory_units::MountMemoryUnit(units[0].id, &letter) != memory_units::AccessResult::SUCCESS)
        return false;
    std::atomic<bool> stop{false};
    std::thread walker([&stop] {
        while (!stop) {
            input::usb::PollHubs();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    std::printf("memory_units: pull the unit while it is written\n");
    std::string path = std::string{letter, ':', '\\'} + "again.bin";
    auto start = std::chrono::steady_clock::now();
    auto lastStart = start;
    bool failed = false;
    while (!failed && std::chrono::steady_clock::now() - start < WAIT_FOR_CHANGE) {
        lastStart = std::chrono::steady_clock::now();
        failed = !WriteFile(path, WRITTEN_BYTES);
    }
    unsigned long took = MillisecondsSince(lastStart);
    if (failed) {
        Check(took < 4000, "a write to a pulled unit fails", std::to_string(took) + " ms");
        bool gone = WalkHubsUntil(WAIT_FOR_UNIT, [] {
            return memory_units::ListMemoryUnits().empty();
        });
        Check(gone && !storage::IsDriveMounted(letter), "the unit and its drive letter are gone");
        std::string folder;
        saves::SaveResult prepared = saves::PrepareTitleFolder(&folder);
        Check(prepared == saves::SaveResult::SUCCESS && HoldsPattern(folder + "after_removal.bin", 5000), "the hard disk still works",
              saves::DescribeSaveResult(prepared));
    }
    stop = true;
    walker.join();
    return failed;
}

void Skip(const char *what)
{
    skipped++;
    status::Report(status::Verdict::SKIP, "memory_units: SKIP %s\n", what);
}

void CheckUnit(memory_units::MemoryUnit unit)
{
    char detail[96];
    // The list sends the unit nothing; its size is asked here.
    CheckResult(memory_units::ReadCapacity(unit.id, &unit.sectorCount), memory_units::AccessResult::SUCCESS, "the unit's size is read");
    std::snprintf(detail, sizeof(detail), "port %d slot %c, %lu sectors, %04x:%04x", unit.port, unit.slot ? unit.slot : '-',
                  static_cast<unsigned long>(unit.sectorCount), unit.vendorId, unit.productId);
    Check(unit.port >= 1, "the unit's port", detail);
    // The speed of plain reads, on any unit.
    constexpr uint32_t SPEED_SECTORS = 2048;
    constexpr uint32_t PIECE_SECTORS = 128;
    std::vector<uint8_t> piece(PIECE_SECTORS * memory_units::SECTOR_BYTES);
    memory_units::AccessResult read = memory_units::AccessResult::SUCCESS;
    auto start = std::chrono::steady_clock::now();
    for (uint32_t first = 0; first < SPEED_SECTORS && read == memory_units::AccessResult::SUCCESS; first += PIECE_SECTORS)
        read = memory_units::ReadSectors(unit.id, first, PIECE_SECTORS, piece.data());
    Check(read == memory_units::AccessResult::SUCCESS, "reading its first 1 MB",
          std::string(memory_units::DescribeAccessResult(read)) + " in " + std::to_string(MillisecondsSince(start)) + " ms");
    char letter = 0;
    start = std::chrono::steady_clock::now();
    memory_units::AccessResult mounted = memory_units::MountMemoryUnit(unit.id, &letter);
    Check(mounted == memory_units::AccessResult::SUCCESS, "mounting it",
          std::string(memory_units::DescribeAccessResult(mounted)) + " in " + std::to_string(MillisecondsSince(start)) + " ms");
    if (mounted != memory_units::AccessResult::SUCCESS)
        return;
    std::string drive = std::string{letter, ':', '\\'};
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = storage::ListDirectory(drive.c_str(), &entries);
    Check(listed == storage::ListResult::SUCCESS, "the top folder lists", drive + " " + std::to_string(entries.size()) + " entries: " + Names(entries));
    bool isTestUnit = ReadText(drive + "readme.txt") == README_TEXT;
    CheckResult(memory_units::UnmountMemoryUnit(unit.id), memory_units::AccessResult::SUCCESS, "unmounting it after a look");
    if (!isTestUnit) {
        Skip("everything that writes (not the test's unit: nothing is written to it)");
        return;
    }
    Check(unit.sectorCount == UNIT_SECTORS && Names(entries).find("OMOS/") != std::string::npos, "the test's unit", detail);
    status::Begin("its sectors");
    CheckSectors(unit);
    status::Begin("its files");
    CheckResult(memory_units::MountMemoryUnit(unit.id, &letter), memory_units::AccessResult::SUCCESS, "mounting it for its files");
    CheckImageFiles(drive);
    CheckWriting(letter);
    CheckUnmounting(unit, letter);
    status::Begin("pulling it out");
    if (!CheckRemoval(unit.id, letter)) {
        Skip("the unit was not pulled out");
        return;
    }
    status::Begin("an unformatted unit");
    if (!CheckFormatting()) {
        Skip("no other unit was plugged in");
        return;
    }
    status::Begin("pulling it out while it is written");
    if (!CheckRemovalWhileWriting())
        Skip("the unit was not pulled out while it was written");
}

}  // namespace

int main(int, char **)
{
    status::Start("memory_units", 7);
    status::Begin("waiting for a memory unit");
    input::usb::Start();
    std::printf("memory_units: ready\n");
    Check(memory_units::Start(), "the kernel devices are made");
    std::vector<memory_units::MemoryUnit> units;
    auto start = std::chrono::steady_clock::now();
    auto slowestList = std::chrono::steady_clock::duration::zero();
    while (units.empty() && std::chrono::steady_clock::now() - start < WAIT_FOR_UNIT) {
        input::usb::PollHubs();
        auto listStart = std::chrono::steady_clock::now();
        units = memory_units::ListMemoryUnits();
        slowestList = std::max(slowestList, std::chrono::steady_clock::now() - listStart);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    Check(units.size() == 1, "one memory unit found", std::to_string(units.size()) + " unit(s)");
    auto slowestMs = std::chrono::duration_cast<std::chrono::milliseconds>(slowestList).count();
    Check(slowestMs < 5, "listing the units never waits", "slowest list " + std::to_string(slowestMs) + " ms");
    if (units.size() == 1) {
        status::Begin("looking at it");
        CheckUnit(units[0]);
    }
    std::printf("memory_units: done, %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
