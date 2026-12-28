// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2004 Craig Edwards
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2017-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The running title and the titles it starts: where its image came from, its sections, the data it was launched with,
// launching another title or the dashboard, rebooting and switching off. The C API is <xodk/title/title.h>.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <xodk/graphics/image.hpp>

namespace xodk::title {

// How the running title was started (the kernel's launch data types).
enum class LaunchKind : uint32_t {
    BY_TITLE = 0,         // another title launched it, maybe with data (GetLaunchData)
    BY_DASHBOARD = 2,     // the dashboard, or a cold boot
    UNKNOWN = 0xFFFFFFFF, // the launch data could not be read
};

// Why a title sends the user to the dashboard; the dashboard opens the matching page.
enum class DashboardPage : uint32_t {
    MAIN = 0,
    ERROR = 1,
    SAVED_GAMES = 2,
    SETTINGS = 3,
    MUSIC = 4,
    NETWORK = 6,
};

// The size of the data one title can hand the next (LaunchTitle).
inline constexpr size_t LAUNCH_DATA_BYTES = 3072;

// The whole launch data page the kernel hands from one title to the next: its header (the launch type, the title ID
// of the title that wrote it, the path launched, flags) and the LAUNCH_DATA_BYTES of data at its end.
inline constexpr size_t LAUNCH_PAGE_BYTES = 4096;

// The longest title name the image's certificate holds, in UTF-16 code units.
inline constexpr size_t TITLE_NAME_CHARACTERS = 40;

// The running title's ID, from its image's certificate (XODK_TITLE_ID in its Makefile): the dashboard keeps the title's
// saves in E:\UDATA\ under this number in hexadecimal (<xodk/console/saves.hpp>).
[[nodiscard]] uint32_t GetTitleId();

// The running title's name, from its image's certificate (XODK_TITLE in its Makefile), in UTF-16 as stored there; at
// most TITLE_NAME_CHARACTERS long.
[[nodiscard]] std::u16string GetTitleName();

// Copies the kernel path of the running title's image ("\Device\CdRom0\default.xbe") into path, which holds size bytes.
// Returns false when it does not fit.
[[nodiscard]] bool GetImagePath(char *path, size_t size);

// One section of the running title's image: its name, where it is loaded and how many bytes it has there.
struct Section {
    const char *name;
    void *address;
    size_t size;
};

// The running title's section called name, or nothing when it has none. The title images' sections ("$$XTIMAGE",
// "$$XSIMAGE") and the files of XODK_XBE_FILES are never loaded: nothing is mapped at their addresses, and
// ReadOwnSection reads them from the XBE.
[[nodiscard]] std::optional<Section> FindSection(const char *name);

// How the running title was started; data points to the LAUNCH_DATA_BYTES another title passed (BY_TITLE).
[[nodiscard]] LaunchKind GetLaunchData(const uint8_t **data);

// Starts the title at path (a drive path, "E:\Apps\Player\default.xbe", or a kernel path), passing it data
// (LAUNCH_DATA_BYTES, or null). Returns false, with the title still running, when the path's drive is not mapped or
// no file is there.
[[nodiscard]] bool LaunchTitle(const char *path, const void *data);

// What LaunchTitle writes into the launch data page for the title it starts, for a dashboard or a launcher that must
// start a title as another program would have: the two header fields the title started reads back (GetLaunchData gives
// the type, CopyLaunchPage the whole page with the type in its first four bytes and the title ID in the next four) and
// the data.
struct LaunchPage {
    uint32_t launchDataType;  // the kernel's launch data type: LaunchKind's values, or another the title started knows
    uint32_t titleId;         // the title ID the page names as the one that launched it
    const void *data;         // size bytes for the start of the page's data area, the rest of it zero; null for none
    size_t size;              // at most LAUNCH_DATA_BYTES
};

// Starts the title at path as LaunchTitle(path, data) does (the same paths, exit steps and quick reboot), with page's
// launch type and title ID in the launch data page in place of BY_TITLE and the running title's ID. Returns false,
// with the title still running, when page.size is more than LAUNCH_DATA_BYTES, the path's drive is not mapped or no
// file is there.
[[nodiscard]] bool LaunchTitle(const char *path, const LaunchPage &page);

// The same, with a way back: the running title's own path goes with the launch (in the launch data page's spare
// room, not in data), so the title started can come back to it with ReturnToCaller. For a menu that starts tools.
[[nodiscard]] bool LaunchTitleAndReturn(const char *path, const void *data);

// A copy of the launch data page the kernel handed this title, LAUNCH_PAGE_BYTES long; empty when it was handed none.
// For a title started in place of another (a menu shown before a title) that then starts it as it was meant to be
// started, with RelaunchWithPage.
[[nodiscard]] std::vector<uint8_t> CopyLaunchPage();

// Puts page (LAUNCH_PAGE_BYTES, as CopyLaunchPage gave it) back as the launch data page unchanged, its launch type,
// title ID, path and data included, runs the exit steps and quick-reboots, so the kernel starts what page names.
// Returns false, with the title still running, when page is not LAUNCH_PAGE_BYTES long or there is no memory for it.
[[nodiscard]] bool RelaunchWithPage(std::span<const uint8_t> page);

// The kernel path of the title that started this one with LaunchTitleAndReturn; empty when it was started any other
// way (by the kernel at power-on, by a dashboard, by LaunchTitle).
[[nodiscard]] std::string GetCallerPath();

// Starts the title that started this one with LaunchTitleAndReturn, after the exit steps; when there is none, or its
// file is gone, opens the dashboard instead. Does not return.
[[noreturn]] void ReturnToCaller();

// --- Disc images

// What mounting or unmounting a disc image did (MountDiscImage, UnmountDiscImage).
enum class DiscImageResult : uint32_t {
    SUCCESS = 0,
    INVALID_PATH = 1,  // the path names no drive or kernel folder, or is too long
    NOT_FOUND = 2,     // no image file at the path
    NO_DEVICE = 3,     // the kernel has no virtual disc device (stock kernels; OXOS has one)
    FAILED = 4,        // the device refused the image (not a disc image, or a part missing)
};

// A short description of result, for logs and messages.
[[nodiscard]] const char *DescribeDiscImageResult(DiscImageResult result);

// Makes the image at path the console's disc (\Device\CdRom0), through the kernel's virtual disc device
// (\Device\CdRom1, the interface NKPatcher's virtual drive defined): an XISO or a full disc dump (.iso) or a CCI
// image (.cci), any form of path LaunchTitle takes. Of a split image name the first part ("Game.1.iso"): "Game.2.iso"
// beside it is added. A mount replaces the one before it and lasts through the quick reboot into the disc's title.
[[nodiscard]] DiscImageResult MountDiscImage(const char *path);

// The drive is the console's disc again.
[[nodiscard]] DiscImageResult UnmountDiscImage();

// Starts the disc's title (\Device\CdRom0\default.xbe) as the drive starts one, on a disc CheckDisc finds a title on
// or after MountDiscImage: the launch data names no launching title, so a launcher carrying a game's certificate does
// not look like the game itself relaunching. Does not return.
[[noreturn]] void LaunchDisc();

// What is in the console's drive (CheckDisc).
enum class DiscState : uint32_t {
    TITLE = 0,         // an Xbox title: LaunchDisc launches it
    DVD_MOVIE = 1,     // a DVD movie
    UNKNOWN_DISC = 2,  // a disc that is neither (an audio CD, a PC disc)
    NO_DISC = 3,       // the tray is empty
    NOT_READY = 4,     // the drive is not ready yet; try again in a moment
    UNREADABLE = 5,    // the drive cannot recognize the disc
    READ_ERROR = 6,    // a read error, after the drive's retries
};

// A short description of state, for logs and messages.
[[nodiscard]] const char *DescribeDiscState(DiscState state);

// What is in the console's drive (\Device\CdRom0), from opening the disc's default.xbe: the kernel reads, checks and
// mounts the disc on that open, and its answer tells a title disc from a video DVD, an audio CD or an empty tray. Takes
// as long as the drive needs to start the disc.
[[nodiscard]] DiscState CheckDisc();

// How many times the drive's tray changed (opened, closed, a disc found or taken out) since the console started, from
// the system controller: no disc is read. A new count means CheckDisc's answer may have changed, so a screen that
// shows what is in the drive checks the disc again only then. Each call can be a system controller transaction, so
// ask every second or two (XODK Dash asks every 2 s on a thread of its own), never every frame.
[[nodiscard]] uint32_t GetTrayChangeCount();

// --- XBE files

// What an XBE's certificate says of its title.
struct XbeTitle {
    uint32_t id = 0;   // the title ID: the name of its folders under E:\UDATA and E:\TDATA, and what an online service knows it by
    std::string name;  // as UTF-8; empty when the certificate names none
};

// The title ID and the title name in the certificate of the XBE at xbePath. False, with title left as it is, when the
// file cannot be read or is not an XBE. One read of the XBE's first 4 KB (64 KB for a certificate beyond them).
[[nodiscard]] bool ReadXbeTitle(const char *xbePath, XbeTitle *title);

// The title name in the XBE at xbePath (its certificate's), as UTF-8; empty when the file is not an XBE or names no
// title.
[[nodiscard]] std::string ReadTitleName(const char *xbePath);

// UTF-16 text (at most characters units, or up to a 0) as UTF-8: the form XBE names and save names take.
[[nodiscard]] std::string ConvertUtf16ToUtf8(const uint16_t *text, size_t characters);

// --- Title images

// The two pictures a title carries for dashboards: the title image (the title's icon, 128 x 128 by convention) and the
// save image shown beside its saved data (64 x 64). An XBE holds each as an image file in a section of its own, which
// the kernel never loads; the title's Makefile names the pictures (XODK_TITLE_IMAGE, XODK_SAVE_IMAGE in xodk.mk).
enum class TitleImageKind : uint8_t {
    TITLE,  // the section "$$XTIMAGE"; beside saved data, TitleImage.xbx
    SAVE,   // the section "$$XSIMAGE"; beside saved data, SaveImage.xbx
};

inline constexpr const char *TITLE_IMAGE_SECTION = "$$XTIMAGE";
inline constexpr const char *SAVE_IMAGE_SECTION = "$$XSIMAGE";

// The largest image file read from an XBE or written beside saved data; a larger section is not taken for a picture.
inline constexpr size_t MAX_IMAGE_FILE_BYTES = 256 * 1024;

// What reading a section out of an XBE file did (ReadXbeSection, ReadOwnSection).
enum class SectionResult : uint8_t {
    SUCCESS,
    CANNOT_OPEN,      // the file is not there or cannot be opened (the running title's own: it is being written)
    NOT_AN_XBE,       // the file does not begin as an XBE does
    NO_SUCH_SECTION,  // the XBE has no section of that name (an XBE built without the file, or an older version of it)
    TOO_LARGE,        // the section holds more than the caller's limit
    TRUNCATED,        // the section reaches past the file's end, or its bytes could not be read
    CHANGED,          // the file changed while it was read: nothing of it is given
};

// A short description of result, for logs and messages.
[[nodiscard]] const char *DescribeSectionResult(SectionResult result);

// The bytes the XBE at xbePath holds for its section called name (the name as the XBE spells it, compared exactly),
// in bytes, whose memory the call allocates and the caller frees (it is the vector's: let it go, or swap it empty).
// Everything is read from the file as it is at the call: its own headers say where the section lies, and they are
// checked against the file's size. On any other result than SUCCESS bytes is left empty: never part of a section, and
// never another file's bytes. A section larger than maxBytes is refused. Reads the XBE's headers (4 KB, up to 64 KB
// when they are longer) and the section. Any thread.
[[nodiscard]] SectionResult ReadXbeSection(const char *xbePath, const char *name, size_t maxBytes, std::vector<uint8_t> *bytes);

// The same for a section of the running title's own XBE: a file the title carries inside its XBE (XODK_XBE_FILES in
// its Makefile: "ca_bundle=assets/roots.pem" is read as ReadOwnSection("ca_bundle", ...)), which the kernel never
// loads, so it costs the running title no memory until this call and none once bytes is freed. The file is opened by
// the image path the kernel started the title from (GetImagePath, "\Device\Harddisk0\Partition1\apps\menu.xbe"),
// under whatever name it has, never through D: or another drive letter, which a title may map elsewhere. It is read as
// it is on the disk now, not as it was loaded: when the XBE was replaced since the title started (an update installed
// over a running title), the section is the new file's, and NO_SUCH_SECTION when that one has none. While another
// program writes the file the call gives CANNOT_OPEN, and writers wait while it reads. It touches no state of the
// title's: safe from any thread, a worker's too, and from several at once.
[[nodiscard]] SectionResult ReadOwnSection(const char *name, size_t maxBytes, std::vector<uint8_t> *bytes);

// The image file of the XBE at xbePath (its section for kind), as TitleImage.xbx and SaveImage.xbx hold it; false when
// the XBE has none.
[[nodiscard]] bool ReadXbeImageFile(const char *xbePath, TitleImageKind kind, std::vector<uint8_t> *file);

// The same for the running title, read from its own XBE on disk (ReadOwnSection; the section costs a running title no
// memory): one file read, for when the picture is needed, never each frame. False when the title was built without one
// (XODK_TITLE_IMAGE = none) or its XBE cannot be read.
[[nodiscard]] bool ReadOwnImageFile(TitleImageKind kind, std::vector<uint8_t> *file);

// The texture in an image file (the bytes of a section, or of a .xbx file): one 2D texture in an XPR0 container. A DXT1
// texture's blocks come out as they are, for the GPU to sample (canvas::CreateCompressedTexture,
// gl::UploadCompressedImage): one level, the image's first. False, with image left as it is, for anything else: no XPR0
// container, another texture format, a file cut short.
[[nodiscard]] bool ParseImageFile(std::span<const uint8_t> file, graphics::image::CompressedImage *image);

// The same decoded to A8R8G8B8 pixels (alpha 0 where a DXT1 block marks a texel transparent), for a dashboard to draw
// or scale.
[[nodiscard]] bool DecodeImageFile(std::span<const uint8_t> file, graphics::image::Image *image);

// The picture of the XBE at xbePath as pixels: ReadXbeImageFile and DecodeImageFile. False, with image left as it is,
// when the XBE has no picture of that kind or it is not a DXT1 texture.
[[nodiscard]] bool ReadXbeImage(const char *xbePath, TitleImageKind kind, graphics::image::Image *image);

// --- Leaving the title

// A step run just before the title ends: before LaunchTitle, LaunchDisc and LaunchDashboard start the next title, and
// before Reboot and PowerOff. The SDK's parts that hold hardware register theirs (the gamepad events stop the USB host),
// so the next title finds it stopped; a title registers its own the same way. Steps run once, the last added first.
using ExitStep = void (*)();

// Adds step (at most 16 steps; a step added twice runs once).
void AddExitStep(ExitStep step);

// Runs the exit steps now and forgets them. The launch and power calls do this themselves.
void RunExitSteps();

// --- The dashboard and the power

// Ends the running title and opens the dashboard at page. Does not return.
[[noreturn]] void LaunchDashboard(DashboardPage page);

// Restarts the console from its boot animation. Does not return.
[[noreturn]] void Reboot();

// A quick reboot: the kernel starts again without the boot animation and runs what the launch data page names (the
// dashboard when it names nothing). Does not return.
[[noreturn]] void QuickReboot();

// Resets the console through its system management controller at once, as a reset button would: everything starts
// again from the BIOS. Abrupt: the kernel's own shutdown does not run, so files are not flushed and a disk the kernel
// marks while it is in use (OXOS's exFAT) is left marked and checked at the next power-on. Prefer Reboot, which goes
// through the kernel. Does not return.
[[noreturn]] void ResetConsole();

// Switches the console off, as its power button does. Does not return.
[[noreturn]] void PowerOff();

}  // namespace xodk::title
