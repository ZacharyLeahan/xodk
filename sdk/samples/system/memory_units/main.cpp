// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Memory units: lists the units plugged into the controllers every frame (console::memory_units::ListMemoryUnits sends
// them nothing, so it never waits). Opening one mounts it: it gets a drive letter, and its folders, files, free space and
// saves are used as the hard disk's are. A unit without a file system can be formatted. The calls that talk to the unit
// run only when a button asks for them.
//
// Controls: D-pad up and down choose, A opens a unit, a folder or a file, B goes back up, X writes a save on the open
// unit, Y pressed twice formats a unit that is not formatted (any other button in between cancels).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <xodk.hpp>

using namespace xodk;
using debug::screen::Print;
namespace gamepad = xodk::input::gamepad;
namespace memory_units = xodk::console::memory_units;
namespace saves = xodk::console::saves;
namespace storage = xodk::console::storage;

namespace {

// The bytes of a file shown.
constexpr size_t SHOWN_BYTES = 64;
// The rows of a list shown at once.
constexpr size_t SHOWN_ROWS = 16;
constexpr const char *SAVE_NAME = "Memory unit sample";

struct State {
    std::vector<memory_units::MemoryUnit> units;  // ListMemoryUnits, each frame
    uint32_t openUnit = 0;                        // the unit being browsed, 0 for the list of units
    std::string unitName;                         // its name, empty when it has none
    char drive = 0;                               // its drive letter
    uint64_t freeBytes = 0;                       // its free space
    std::string folder;                           // the folder listed, "H:\" for the top
    std::vector<storage::DirectoryEntry> entries; // its entries
    uint32_t formatUnit = 0;                      // the unit Y was pressed for once
    size_t chosen = 0;                            // the row chosen
    std::vector<std::string> message;             // what the last action gave, under the list
    bool redraw = true;
};

std::string Describe(const memory_units::MemoryUnit &unit)
{
    char text[96];
    std::snprintf(text, sizeof(text), "port %d%s%c  %04x:%04x  %s", unit.port, unit.slot != 0 ? ", slot " : "", unit.slot != 0 ? unit.slot : ' ',
                  unit.vendorId, unit.productId, unit.sectorCount != 0 ? (std::to_string(unit.sectorCount / 2048) + " MB").c_str() : "size not read yet");
    return text;
}

void Say(State &state, std::vector<std::string> lines)
{
    state.message = std::move(lines);
    state.redraw = true;
}

// Lists the open folder and asks for the unit's free space.
void ListFolder(State &state)
{
    storage::ListResult listed = storage::ListDirectory(state.folder.c_str(), &state.entries);
    std::optional<storage::DriveSpace> space = storage::GetDriveSpace(state.folder.c_str());
    state.freeBytes = space ? space->freeBytes : 0;
    state.chosen = 0;
    if (listed == storage::ListResult::SUCCESS)
        Say(state, {});
    else
        Say(state, {std::string("Listing failed: ") + storage::DescribeListResult(listed)});
}

void OpenUnit(State &state, const memory_units::MemoryUnit &unit)
{
    memory_units::AccessResult mounted = memory_units::MountMemoryUnit(unit.id, &state.drive);
    if (mounted == memory_units::AccessResult::NOT_FORMATTED) {
        Say(state, {"The unit is not formatted. Y: format it"});
        return;
    }
    if (mounted != memory_units::AccessResult::SUCCESS) {
        Say(state, {std::string("Mounting failed: ") + memory_units::DescribeAccessResult(mounted)});
        return;
    }
    // A unit whose name cannot be read is shown without one.
    static_cast<void>(memory_units::ReadUnitName(unit.id, &state.unitName));
    state.openUnit = unit.id;
    state.folder = std::string{state.drive, ':', '\\'};
    ListFolder(state);
}

// Formats the unit after a second press, and only one that has no file system.
void FormatUnit(State &state, const memory_units::MemoryUnit &unit)
{
    char drive = 0;
    memory_units::AccessResult mounted = memory_units::MountMemoryUnit(unit.id, &drive);
    if (mounted != memory_units::AccessResult::NOT_FORMATTED) {
        Say(state, {mounted == memory_units::AccessResult::SUCCESS ? "The unit is formatted already." : memory_units::DescribeAccessResult(mounted)});
        return;
    }
    if (state.formatUnit != unit.id) {
        state.formatUnit = unit.id;
        Say(state, {"Everything on the unit will be lost. Y: format it now"});
        return;
    }
    state.formatUnit = 0;
    memory_units::AccessResult formatted = memory_units::FormatMemoryUnit(unit.id);
    if (formatted == memory_units::AccessResult::SUCCESS)
        OpenUnit(state, unit);
    else
        Say(state, {std::string("Formatting failed: ") + memory_units::DescribeAccessResult(formatted)});
}

// Writes a save the dashboard lists on the unit, as it does on the hard disk: only the drive differs.
void WriteSave(State &state)
{
    std::string folder;
    saves::SaveResult opened = saves::OpenSave(SAVE_NAME, &folder, state.drive);
    if (opened != saves::SaveResult::SUCCESS) {
        Say(state, {std::string("Saving failed: ") + saves::DescribeSaveResult(opened)});
        return;
    }
    std::string path = folder + "progress.txt";
    std::FILE *file = std::fopen(path.c_str(), "wb");
    bool written = file != nullptr && std::fputs("Level 3\r\n", file) >= 0;
    if (file != nullptr)
        written = std::fclose(file) == 0 && written;
    ListFolder(state);
    Say(state, {(written ? "Written: " : "Could not write ") + path});
}

void ReadChosenFile(State &state, const storage::DirectoryEntry &entry)
{
    std::string path = state.folder + entry.name;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        Say(state, {"Could not open " + path});
        return;
    }
    uint8_t contents[SHOWN_BYTES];
    size_t count = std::fread(contents, 1, sizeof(contents), file);
    bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) {
        Say(state, {"Could not read " + path});
        return;
    }
    std::vector<std::string> lines = {entry.name + ", the first " + std::to_string(count) + " bytes:"};
    for (size_t row = 0; row < count; row += 16) {
        std::string hex;
        for (size_t index = row; index < std::min(row + 16, count); index++) {
            char byte[4];
            std::snprintf(byte, sizeof(byte), "%02x ", contents[index]);
            hex += byte;
        }
        lines.push_back("  " + hex);
    }
    Say(state, lines);
}

// Up one folder; from the top, back to the units, unmounting this one.
void GoUp(State &state)
{
    constexpr size_t TOP_LENGTH = 3; // "H:\"
    if (state.folder.size() == TOP_LENGTH) {
        memory_units::AccessResult unmounted = memory_units::UnmountMemoryUnit(state.openUnit);
        state.openUnit = 0;
        state.chosen = 0;
        if (unmounted == memory_units::AccessResult::SUCCESS)
            Say(state, {});
        else
            Say(state, {std::string("Unmounting failed: ") + memory_units::DescribeAccessResult(unmounted)});
        return;
    }
    // "H:\Saves\Title\" -> "H:\Saves\"
    state.folder.pop_back();
    state.folder.erase(state.folder.rfind('\\') + 1);
    ListFolder(state);
}

void OnButton(State &state, gamepad::Button button)
{
    if (state.formatUnit != 0 && button != gamepad::Button::Y) {
        state.formatUnit = 0;
        Say(state, {});
    }
    size_t rows = state.openUnit == 0 ? state.units.size() : state.entries.size();
    if (button == gamepad::Button::DPAD_UP && state.chosen > 0) {
        state.chosen--;
        state.redraw = true;
    } else if (button == gamepad::Button::DPAD_DOWN && state.chosen + 1 < rows) {
        state.chosen++;
        state.redraw = true;
    } else if (button == gamepad::Button::B && state.openUnit != 0) {
        GoUp(state);
    } else if (button == gamepad::Button::X && state.openUnit != 0) {
        WriteSave(state);
    } else if (button == gamepad::Button::Y && state.openUnit == 0 && state.chosen < rows) {
        FormatUnit(state, state.units[state.chosen]);
    } else if (button == gamepad::Button::A && state.chosen < rows) {
        if (state.openUnit == 0) {
            OpenUnit(state, state.units[state.chosen]);
            return;
        }
        const storage::DirectoryEntry &entry = state.entries[state.chosen];
        if (entry.isDirectory) {
            state.folder += entry.name + "\\";
            ListFolder(state);
        } else {
            ReadChosenFile(state, entry);
        }
    }
}

void Draw(const State &state)
{
    debug::screen::Clear();
    if (state.openUnit == 0) {
        Print("Memory units (A: open)\n\n");
        if (state.units.empty())
            Print("  None: plug a memory unit into a controller.\n");
        for (size_t index = 0; index < state.units.size(); index++)
            Print("%s %s\n", index == state.chosen ? ">" : " ", Describe(state.units[index]).c_str());
    } else {
        Print("%s%s%s   (A: open, B: up, X: write a save)\n", state.unitName.c_str(), state.unitName.empty() ? "" : "  ", state.folder.c_str());
        Print("%llu KB free\n\n", static_cast<unsigned long long>(state.freeBytes / 1024));
        if (state.entries.empty())
            Print("  (empty)\n");
        size_t first = state.chosen >= SHOWN_ROWS ? state.chosen - SHOWN_ROWS + 1 : 0;
        for (size_t index = first; index < state.entries.size() && index < first + SHOWN_ROWS; index++) {
            const storage::DirectoryEntry &entry = state.entries[index];
            if (entry.isDirectory)
                Print("%s %s\\\n", index == state.chosen ? ">" : " ", entry.name.c_str());
            else
                Print("%s %-42s %10llu\n", index == state.chosen ? ">" : " ", entry.name.c_str(), static_cast<unsigned long long>(entry.size));
        }
    }
    Print("\n");
    for (const std::string &line : state.message)
        Print("%s\n", line.c_str());
}

// Whether the units listed differ from the ones shown (a unit came, went or got its size).
bool Changed(const std::vector<memory_units::MemoryUnit> &shown, const std::vector<memory_units::MemoryUnit> &now)
{
    return !std::equal(shown.begin(), shown.end(), now.begin(), now.end(), [](const auto &a, const auto &b) {
        return a.id == b.id && a.sectorCount == b.sectorCount;
    });
}

}  // namespace

int main()
{
    if (!graphics::video::SetMode(640, 480, 32, graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    // The memory unit driver joins the USB host before the first hub walk, which gamepad::Start makes.
    input::usb::Start();
    if (!memory_units::Start())
        return 1;
    gamepad::Start();
    State state;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                OnButton(state, event.button);
        }
        std::vector<memory_units::MemoryUnit> units = memory_units::ListMemoryUnits();
        if (Changed(state.units, units)) {
            state.units = std::move(units);
            state.chosen = std::min(state.chosen, state.units.empty() ? 0 : state.units.size() - 1);
            bool stillThere = std::any_of(state.units.begin(), state.units.end(), [&](const memory_units::MemoryUnit &unit) {
                return unit.id == state.openUnit;
            });
            if (state.openUnit != 0 && !stillThere) {
                state.openUnit = 0;
                Say(state, {"The unit was pulled out."});
            }
            state.redraw = true;
        }
        if (state.redraw) {
            Draw(state);
            state.redraw = false;
        }
        graphics::video::WaitForVerticalBlank();
    }
}
