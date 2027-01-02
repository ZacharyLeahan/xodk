memory_units
============

![screenshot](screenshot.png)

Memory units, through `console::memory_units` (`<xodk/console/memory_units.hpp>`):
- `ListMemoryUnits` lists the units plugged in, every frame: it sends the units nothing and never waits, so a unit whose
  size has not been read yet shows "size not read yet";
- A on a unit mounts it (`MountMemoryUnit`) and lists its drive with `storage::ListDirectory`; its name comes from
  `ReadUnitName`, its free space from `storage::GetDriveSpace`;
- A on a folder lists it, A on a file reads its first 64 bytes with `fopen` and `fread`;
- X writes a save on the unit with `saves::OpenSave`, given the unit's drive letter;
- B at the top of the unit unmounts it (`UnmountMemoryUnit`);
- Y pressed twice formats a unit (`FormatMemoryUnit`), only when mounting it said that it is not formatted.

The memory unit driver is registered (`memory_units::Start`) after `input::usb::Start` and before `gamepad::Start`, whose
hub walk finds the units already plugged in. The calls that talk to a unit wait for its answers, so they run only when a
button asks for them, never every frame.

**Controls:** D-pad up and down choose, A opens a unit, a folder or a file, B goes back up, X writes a save, Y
pressed twice formats an unformatted unit (any other button in between cancels). The screenshot is from xemu, with the
test unit of `tests/memory_units` in front port 2 (xemu has no controller slot to report).
