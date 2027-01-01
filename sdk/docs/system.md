# Drives, disc images, saves, title images and memory units

## D: is the title's own folder

- Before `main`, XODK links D: to the folder the XBE was loaded from, whatever started it: a dashboard, a launcher, a
  debugger, or the kernel starting it as the dashboard (which maps no D:).
- A title started from the disc keeps D: as the disc.
- Its own files are read as `D:\music\track.ogg`.
- Paths, `<fstream>` and `<filesystem>` on the console: [porting](porting.md).

## Disc images

`make iso` builds a disc image of the title that xemu or an ISO launcher can mount, in `build/<XODK_TITLE>/`:
`<XODK_TITLE>.iso` and, beside it, `default.xbe`, XODK's ISO launcher carrying the title's ID, name and picture. Copy the folder to the console's disk;
starting it mounts the image as the console's disc and starts the title from it, with D: the disc. It needs a kernel with
a virtual disc device, as OXOS's (`\Device\CdRom1`); on a stock kernel the launcher says so.

- `xodk isonator` does the same for other images and extracted titles (`--help`; `tools/isonator/README.md`).
- Titles that start images themselves (menus, launchers) use `xodk/title/title.hpp`:
  `MountDiscImage("F:\titles\Title\Title.iso")`, then `LaunchDisc()`; `UnmountDiscImage()` gives the drive back. Each
  returns a `DiscImageResult` (`DescribeDiscImageResult` names it): `NO_DEVICE` on a kernel without the device.
- A split image (`Title.1.iso`, `Title.2.iso`, for FATX's 4 GB file limit) is mounted by its first part.
- `CheckDisc()` returns what is in the DVD drive: `TITLE`, `DVD_MOVIE`, `UNKNOWN_DISC` (an audio CD or a PC disc),
  `NO_DISC`, `NOT_READY`, `UNREADABLE` or `READ_ERROR`. If it returns `TITLE`, `LaunchDisc()` launches it.

## Starting a title with a way back

A menu that starts tools (a boot manager, a launcher) starts them with `title::LaunchTitleAndReturn(path, data)`
instead of `LaunchTitle`: the menu's own path goes along, in the launch data page's spare room, so `data`'s
`LAUNCH_DATA_BYTES` stay the title's. The title started reads it with `title::GetCallerPath()` (empty when anything else
started it: the kernel at power-on, a dashboard, `LaunchTitle`) and goes back with `title::ReturnToCaller()`, which runs
the exit steps and starts the caller, or the dashboard when there is no caller or its file is gone. Every other launch
clears the caller, so a title never finds an old one.

```cpp
// At the end of a tool: back to the menu that started it, or on to the dashboard.
xodk::title::ReturnToCaller();
```

A title started in place of another (a menu the console shows before a title starts) starts that title afterwards as it
was meant to be started: `title::CopyLaunchPage()` at its start keeps the launch data page it was handed (its launch
type, the title ID that wrote it, the path and the data, `LAUNCH_PAGE_BYTES`), and `title::RelaunchWithPage(page)` puts
it back unchanged and quick-reboots into it.

A dashboard or a launcher that must start a title as another program would have names the launch type and the
launching title's ID itself: `title::LaunchTitle(path, title::LaunchPage{type, titleId, data, size})` writes them into
the launch data page's header, with `size` bytes of data (at most `LAUNCH_DATA_BYTES`), in place of `BY_TITLE` and the
running title's own ID. The title started reads the type with `title::GetLaunchData` and the whole page, the title ID
in its bytes 4 to 7, with `title::CopyLaunchPage()`.

```cpp
// The title started finds LaunchKind::BY_DASHBOARD and this title's ID in its launch data page, and no data.
xodk::title::LaunchPage page{static_cast<uint32_t>(xodk::title::LaunchKind::BY_DASHBOARD), xodk::title::GetTitleId(), nullptr, 0};
if (!xodk::title::LaunchTitle("E:\\Apps\\Player\\default.xbe", page))
    ...                                          // still running: no file there, or the drive is not mapped
```

## The last frame, from one title to the next

When an XODK title that draws with the GPU (OpenGL, SDL's renderer, `xodk::graphics::gpu`) starts another title or
the dashboard, its last frame stays on screen through the reboot, in the block the kernel keeps for the next title, as
the stock dashboard does, as long as the GPU still runs when it calls `title::LaunchTitle` (keep the window, the
OpenGL context or `gpu::Initialize` up until then). Titles that set a video mode free it. SDL windows, OpenGL contexts and the GPU keep the
picture on screen until their first frame, so a title starts without a black screen in between.

To play a transition from it (`gl::SetPreviousTitleScreen`, [OpenGL](opengl.md)) or use it otherwise, take it
before `video::SetMode` or SDL's window:

```cpp
xodk::graphics::video::PreviousTitleFrame previous;
if (xodk::graphics::video::TakePreviousTitleFrame(&previous)) {
    // previous.pixels, .pitch, .width, .height, .bitsPerPixel (32: BGRA bytes; 16: R5G6B5)
}
// ... once the title's own frames show and the texture is made:
xodk::graphics::video::ReleasePreviousTitleFrame();
```

`SetMode(..., StartPicture::KEEP)` copies it into the new framebuffer instead, for a start with no black in between.

## Hardware the title before left running

A quick reboot starts the next title without resetting the audio hardware or the GPU. A title that left with its
audio playing, a video overlay showing or the GPU still drawing hands them over that way, and they go on using
memory that is free for the new title. XODK's start-up stops them before the title's first allocation: the AC97 bus
masters and the APU's processors, a video overlay, and the GPU's FIFO once it has finished what was already sent.
The framebuffer on screen stays, so the last frame is still handed over. With nothing running it costs a few
register reads.

A title that must see the hardware as the kernel handed it over (a hardware test) turns the stop off by defining, in
any one source file:

```cpp
extern "C" int xodk_stop_inherited_hardware = 0;
```

## Saves

Saves go where the dashboard looks, so its memory screen lists them under the title's name and can delete them
(`xodk/console/saves.hpp`):

```
E:\UDATA\<title ID>\           eight hexadecimal digits: XODK_TITLE_ID in the Makefile
    TitleMeta.xbx              the title's name (XODK_TITLE)
    TitleImage.xbx             the title image (XODK_TITLE_IMAGE), shown beside the title
    SaveImage.xbx              the save image (XODK_SAVE_IMAGE), shown beside each save without one of its own
    <save>\                    one folder per save
        SaveMeta.xbx           the save's name, as the dashboard shows it
        ...                    the title's files
```

`saves::ReadTitleName(titleId, &name)` reads any title's name from the `TitleMeta.xbx` this console holds of it
(`E:\UDATA`, else `E:\TDATA`), and `title::ReadXbeTitle(path, &title)` an XBE's title ID and name: how a dashboard
names the title a friend is in (`live::Friend::titleId`).

- `XODK_TITLE_ID := AB-001`: a prefix of two capital letters and a number from 1 to 65535. Give each title its own: two
  titles with one ID share their saves, and online services take them for one title.
- **Choose a prefix of your own** (`AB` is only an example). Check the [list of prefixes in use](https://xboxdevwiki.net/Xbe#Title_ID)
  first and take none of those: they belong to the publishers of retail titles. Don't use `XK` (XODK's and OXOS's own
  titles) or `XO` (`hello_world` and titles without an ID) either.
- Eight hexadecimal digits work too, for a title that already has an ID.
- Titles without one share XO-000; the build warns.
- `xodk::console::saves::OpenSave("Profile", &folder)` makes or opens a save and gives its folder; `DeleteSave` deletes one.

SDL does the same:

| Call | Is |
|---|---|
| `SDL_GetPrefPath(organisation, application)`, `SDL_OpenUserStorage(organisation, application, 0)` | the save named `application` |
| `SDL_GetStorageSpaceRemaining` | E:'s free space |
| `SDL_GetUserFolder` | the title's folder |
| `SDL_GetBasePath`, `SDL_OpenTitleStorage` | the title's own folder, `D:\` |

The two pictures are written by the first `PrepareTitleFolder`, `OpenSave` or `ListSaves` of a run, from the title's
XBE, and again only when they changed. A save that needs a picture of its own writes a `SaveImage.xbx` into its folder.

Sample: `samples/system/saves`.

## Title images

A title's XBE carries two pictures for dashboards: the title image, its icon in a list of titles, and the save image,
shown beside its saved data. Two settings in the title's Makefile name them, before the `include` of `xodk.mk`:

```make
XODK_TITLE_IMAGE := assets/icon.png      # the title's icon
XODK_SAVE_IMAGE := assets/save.png       # optional: the picture beside its saved data
```

| Setting | Value | The XBE carries |
|---|---|---|
| `XODK_TITLE_IMAGE` | a picture, relative to the Makefile | that picture as the title image, 128 x 128 |
| | not set | XODK's mark (`share/images/default_title_image.png`) |
| | `none` | no title image; dashboards show their own placeholder |
| `XODK_SAVE_IMAGE` | a picture | that picture as the save image, 64 x 64 |
| | not set | the title image's picture, scaled to 64 x 64 (none when the title image is `none`) |
| | `none` | no save image |

What the picture must be, and what the build makes of it (`bin/title_image`):

| | |
|---|---|
| File type | PNG, JPEG, BMP or TGA |
| Size | any; scaled to 128 x 128 (title image) or 64 x 64 (save image) |
| Recommended source | square, 256 x 256 or larger, so the scaling has detail to work from |
| A picture that is not square | fitted into the square with its proportions kept, centred, on black |
| Transparency | none in the XBE: transparent parts become black and soft edges blend into black. Draw the icon on the background it should have |
| Compression | DXT1: two 16-bit colours for each block of 4 x 4 texels. Bold shapes and strong contrast survive; thin lines, small lettering and smooth gradients suffer |
| Drawn size | small: XODK Dash's list draws it at about 23 x 23 pixels at 720p and 15 x 15 at 480p. The icon should read at that size |
| Where to keep it | with the title's other assets, `assets/icon.png` (the layout in `docs/cpp_style.md`, section 3.1) |

- A picture that is not there, or is no picture, fails the build with the setting's name.
- The XBE holds each as one texture in an XPR0 container, in the sections `$$XTIMAGE` and `$$XSIMAGE`. The kernel never
  loads them, so they cost a running title no memory; the XBE grows by 16 KB.
- Beside the title's saved data, the saves module writes both as `TitleImage.xbx` and `SaveImage.xbx`
  ([saves](#saves)), where the dashboard's memory screen reads them.
- `make iso` gives the ISO launcher the title's own title image, so a dashboard shows the title's icon for the
  launcher; a title without one gets a launcher without. The launcher carries no save image.

A dashboard reads another title's picture with `xodk/title/title.hpp`:

| Call | Gives |
|---|---|
| `ReadXbeImage(path, TitleImageKind::TITLE, &image)` | the picture as A8R8G8B8 pixels (`graphics::image::Image`) |
| `ReadXbeImageFile(path, kind, &file)` | the XPR0 file as the XBE holds it |
| `ParseImageFile(file, &compressed)` | its DXT1 blocks for the GPU (`canvas::CreateCompressedTexture`, `gl::UploadCompressedImage`) |
| `DecodeImageFile(file, &image)` | its pixels, also for a `TitleImage.xbx` or `SaveImage.xbx` |
| `ReadOwnImageFile(kind, &file)` | the running title's own, read from its XBE on D: |

Each reads the XBE's headers and the section: once when a list is built, never each frame. Only DXT1 textures are
decoded; an XBE whose picture is in another format reads as having none.

## Files inside the XBE

A title that must be one file carries its data inside its XBE:

```make
XODK_XBE_FILES := ca_bundle=assets/roots.pem   # NAME=file pairs; NAME is the section's name, 1 to 15 characters
```

A file of the SDK's own is named through `XODK`, which the `include` below the setting sets, so it takes `=`:

```make
XODK_XBE_FILES = ca_bundle=$(XODK)/share/certificates/mozilla_ca_bundle.pem
```

- Each file is a section of its own at the end of the XBE's section table, flagged as an inserted file and not
  preloaded: the kernel never loads it, so it costs the running title no memory.
- `title::ReadOwnSection("ca_bundle", maxBytes, &bytes)` (`xodk/title/title.hpp`) reads it when it is needed, into a
  vector the call allocates and the caller frees. It returns a `SectionResult` (`DescribeSectionResult` names it).
- The read is of the XBE file as it is on the disk at the call, opened by the path the kernel started the title from
  (not through `D:`): after an update replaced a running title's XBE, it is the new file's section, and
  `NO_SUCH_SECTION` when the new file has none. A file that changes during the read gives `CHANGED`, never mixed bytes.
- Safe from any thread. One read of the XBE's headers and one of the section; not a call for each frame.
- `title::ReadXbeSection(path, name, maxBytes, &bytes)` does the same for any XBE file.

## Memory units

`<xodk/console/memory_units.hpp>` (C: `<xodk/console/memory_units.h>`) finds memory units on the USB host and mounts them.
The kernel's own FATX driver then serves the unit under a drive letter, and every file call works on it: `fopen`,
`std::fstream`, `storage::ListDirectory`, `storage::GetDriveSpace`, `saves::OpenSave`.

```cpp
namespace memory_units = xodk::console::memory_units;
namespace saves = xodk::console::saves;

xodk::input::usb::Start();
bool ready = memory_units::Start();     // before the first hub walk, or units already plugged in are missed
xodk::input::gamepad::Start();          // walks the hubs

// each frame: sends the units nothing
std::vector<memory_units::MemoryUnit> units = memory_units::ListMemoryUnits();

// when the player picks a unit
char drive = 0;
std::string folder;
if (memory_units::MountMemoryUnit(units[0].id, &drive) == memory_units::AccessResult::SUCCESS
    && saves::OpenSave("Profile", &folder, drive) == saves::SaveResult::SUCCESS)
    WriteProfile(folder + "profile.bin");           // fopen, fwrite, fclose
memory_units::AccessResult unmounted = memory_units::UnmountMemoryUnit(units[0].id);
```

| Call | Does | Waits for the unit |
|---|---|---|
| `ListMemoryUnits` | the units plugged in: port, controller slot (A or B), USB IDs, drive letter while mounted; `sectorCount` is 0 until the size is read | no |
| `MountMemoryUnit`, `UnmountMemoryUnit` | gives a unit its drive letter, takes it away | yes |
| `FormatMemoryUnit` | a new, empty FATX volume with 16 KiB clusters | yes |
| `ReadUnitName`, `WriteUnitName` | the name the dashboard shows, up to 31 characters | yes |
| `ReadCapacity` | the size in 512-byte sectors | yes |
| `ReadSectors`, `WriteSectors` | raw sectors; writes only while the unit is not mounted (IN_USE) | yes |

- **Drive letters** follow the slot: H: and I: are port 1's slots A and B, J: and K: port 2's, up to O:. F: and G: are hard
  disk partitions.
- **Saves** on a unit are in `H:\<title ID>\`, without the hard disk's `UDATA` folder. `saves::OpenSave`, `ListSaves` and
  `DeleteSave` take the drive as their last argument; the C calls end in `_on_drive`.
- **Waiting:** the calls marked yes, and file calls on a unit, block until the unit answers: up to 5 seconds for one that
  stopped answering. Make them from a menu or a loading screen, or on another thread, never from a callback of the USB host.
- **A unit pulled out:** calls with its `id` give NOT_CONNECTED, and file calls on its drive fail. Keep walking the hubs
  (`gamepad::NextButtonEvent`, `SDL_PollEvent` or `input::usb::PollHubs`) and calling `ListMemoryUnits`: it takes the drive
  letter away. A unit plugged in again has a new `id` and is mounted again. Check the result of every write and of `fclose`.
- **Close files before unmounting or formatting:** neither is refused while one is open; the open file then fails.
- **Unmount a unit after a save, before the player pulls it out:** some USB sticks keep the last writes in a cache of their
  own and lose them with the power. `UnmountMemoryUnit` and `FormatMemoryUnit` have the unit write that cache out
  (SYNCHRONIZE CACHE); a unit that does not know the command is unmounted all the same.
- **Offer to format only on NOT_FORMATTED.** Any other result is about the unit or its connection, and its files may be whole.
- **Sizes:** FATX counts a memory unit in 4096-byte sectors. A unit another tool formatted in 512-byte sectors is misread by
  every kernel: format it on the console. Microsoft's own titles take units of up to 4 GB.
- **Writes:** memory units are flash and erase whole blocks, 8 KiB on Microsoft's unit. Every write that makes
  a file longer also writes the cluster table and the folder: write a save with one `fwrite`, from a buffer aligned to 4 bytes
  ([`PERFORMANCE.md`](../PERFORMANCE.md), section 12, has the times).
- **OXOS's `oxos_usb` extension** holds the USB host and, from version 1.0.3, passes memory units on to the title, more
  slowly than the title reaches them itself ([`PERFORMANCE.md`](../PERFORMANCE.md), section 12). With an older version a title
  finds no unit: turn the extension off (`bin/xodk console extension oxos_usb off --reboot`).

Sample: `samples/system/memory_units`.
