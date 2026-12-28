// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A title's pictures on the console: the XBE this test was built into carries its icon (icon.png, XODK_TITLE_IMAGE in
// the Makefile) and the save image made from it as its last two sections, neither loaded by the kernel; the title
// reads both from its XBE on disk (title::ReadOwnImageFile) and decodes them; and the saves module puts both beside
// the title's saved data as TitleImage.xbx and SaveImage.xbx, byte for byte. Each check prints "title_image: PASS ..."
// or "title_image: FAIL ..." to the debug output, then "title_image: done, N passed, M failed". It runs in xemu with
// tests/title_image/run_in_xemu.py.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace title = xodk::title;
namespace saves = xodk::console::saves;
namespace image = xodk::graphics::image;

namespace {

int passed = 0;
int failed = 0;

void Report(bool good, const char *format, ...) __attribute__((format(printf, 2, 3)));

void Report(bool good, const char *format, ...)
{
    char line[240];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "title_image: %s %s\n", good ? "PASS" : "FAIL", line);
}

// --- The sections

// The XBE header the kernel maps at the image's base: the number of sections at 0x11C, the address of their headers
// at 0x120; each header is 56 bytes with its flags first, its sizes in memory and in the file at 8 and 16 and its
// name's address at 20 (tools/cxbe/Xbe.h).
constexpr uintptr_t XBE_BASE = 0x10000;
constexpr uintptr_t XBE_SECTION_COUNT = 0x11C;
constexpr uintptr_t XBE_SECTION_HEADERS = 0x120;
constexpr uintptr_t SECTION_HEADER_BYTES = 56;
constexpr uint32_t SECTION_FLAG_PRELOAD = 0x2;
constexpr uint32_t SECTION_FLAG_INSERTED_FILE = 0x8;
constexpr uint32_t TITLE_IMAGE_FILE_BYTES = 2048 + 128 * 128 / 2;
constexpr uint32_t SAVE_IMAGE_FILE_BYTES = 2048 + 64 * 64 / 2;

uint32_t ReadWord(uintptr_t address)
{
    return *reinterpret_cast<const uint32_t *>(address);
}

// The two pictures are the image's last two sections, flagged inserted file and not preload, of the files' sizes.
void TestSections()
{
    uint32_t count = ReadWord(XBE_BASE + XBE_SECTION_COUNT);
    uintptr_t headers = ReadWord(XBE_BASE + XBE_SECTION_HEADERS);
    const char *const names[] = {title::TITLE_IMAGE_SECTION, title::SAVE_IMAGE_SECTION};
    const uint32_t sizes[] = {TITLE_IMAGE_FILE_BYTES, SAVE_IMAGE_FILE_BYTES};
    Report(count >= 3, "the image has %u sections", static_cast<unsigned>(count));
    for (uint32_t picture = 0; picture < 2 && count >= 3; picture++) {
        uintptr_t header = headers + (count - 2 + picture) * SECTION_HEADER_BYTES;
        const char *name = reinterpret_cast<const char *>(ReadWord(header + 20));
        uint32_t flags = ReadWord(header);
        Report(std::strcmp(name, names[picture]) == 0, "section %u of %u is %s (%s)", static_cast<unsigned>(count - 2 + picture),
               static_cast<unsigned>(count), names[picture], name);
        Report(flags == SECTION_FLAG_INSERTED_FILE && (flags & SECTION_FLAG_PRELOAD) == 0, "%s is an inserted file the kernel does not preload (flags 0x%X)",
               names[picture], static_cast<unsigned>(flags));
        Report(ReadWord(header + 8) == sizes[picture] && ReadWord(header + 16) == sizes[picture], "%s is %u bytes in memory and %u in the file", names[picture],
               static_cast<unsigned>(ReadWord(header + 8)), static_cast<unsigned>(ReadWord(header + 16)));
        std::optional<title::Section> found = title::FindSection(names[picture]);
        Report(found.has_value() && found->size == sizes[picture], "FindSection finds %s", names[picture]);
    }
}

// --- The pictures read back

bool IsNear(uint32_t pixel, uint32_t wanted)
{
    for (int shift = 0; shift < 24; shift += 8) {
        if (std::abs(static_cast<int>((pixel >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 12)
            return false;
    }
    return true;
}

// The files the title reads from its own XBE.
std::vector<uint8_t> titleImageFile;
std::vector<uint8_t> saveImageFile;

// The title reads both pictures from its XBE on disk; they decode to icon.png: 96 x 64, red on the left and blue on the
// right, so with black bars above and below it in the square.
void TestOwnImages()
{
    bool titleRead = title::ReadOwnImageFile(title::TitleImageKind::TITLE, &titleImageFile);
    bool saveRead = title::ReadOwnImageFile(title::TitleImageKind::SAVE, &saveImageFile);
    Report(titleRead && titleImageFile.size() == TITLE_IMAGE_FILE_BYTES, "the title reads its title image from its XBE (%u bytes)",
           static_cast<unsigned>(titleImageFile.size()));
    Report(saveRead && saveImageFile.size() == SAVE_IMAGE_FILE_BYTES, "the title reads its save image from its XBE (%u bytes)",
           static_cast<unsigned>(saveImageFile.size()));
    image::Image picture;
    bool decoded = title::DecodeImageFile(titleImageFile, &picture) && picture.width == 128 && picture.height == 128;
    Report(decoded, "the title image decodes to 128 x 128 pixels");
    if (decoded) {
        Report(IsNear(picture.pixels[64 * 128 + 20], 0xDC1E14) && IsNear(picture.pixels[64 * 128 + 100], 0x141EDC) && IsNear(picture.pixels[8 * 128 + 64], 0),
               "it shows icon.png: red 0x%06X, blue 0x%06X, a bar 0x%06X", static_cast<unsigned>(picture.pixels[64 * 128 + 20] & 0xFFFFFF),
               static_cast<unsigned>(picture.pixels[64 * 128 + 100] & 0xFFFFFF), static_cast<unsigned>(picture.pixels[8 * 128 + 64] & 0xFFFFFF));
    }
    decoded = title::DecodeImageFile(saveImageFile, &picture) && picture.width == 64 && picture.height == 64;
    Report(decoded && IsNear(picture.pixels[32 * 64 + 10], 0xDC1E14) && IsNear(picture.pixels[32 * 64 + 50], 0x141EDC),
           "the save image decodes to 64 x 64 pixels of the same picture");
    image::Image fromPath;
    Report(title::ReadXbeImage("D:\\default.xbe", title::TitleImageKind::TITLE, &fromPath) && fromPath.width == 128,
           "ReadXbeImage reads the running XBE by its path");
}

// --- Beside the saved data

std::vector<uint8_t> ReadFile(const std::string &path)
{
    std::vector<uint8_t> bytes;
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return bytes;
    uint8_t buffer[4096];
    size_t count = 0;
    while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
        bytes.insert(bytes.end(), buffer, buffer + count);
    std::fclose(file);
    return bytes;
}

// The title's folder gets TitleImage.xbx and SaveImage.xbx, the XBE's two files byte for byte, and a save opens as
// before. A run before this one may have left the files: they are removed first, through a path of their own.
void TestSavedData()
{
    char folderName[64];
    std::snprintf(folderName, sizeof(folderName), "%s%08lx\\", saves::USER_DATA_FOLDER, static_cast<unsigned long>(title::GetTitleId()));
    std::remove((std::string(folderName) + "TitleImage.xbx").c_str());
    std::remove((std::string(folderName) + "SaveImage.xbx").c_str());
    std::string folder;
    saves::SaveResult prepared = saves::PrepareTitleFolder(&folder);
    Report(prepared == saves::SaveResult::SUCCESS && folder == folderName, "the title's folder is made (%s, %s)", saves::DescribeSaveResult(prepared),
           folder.c_str());
    std::vector<uint8_t> titleImage = ReadFile(folder + "TitleImage.xbx");
    std::vector<uint8_t> saveImage = ReadFile(folder + "SaveImage.xbx");
    Report(!titleImage.empty() && titleImage == titleImageFile, "TitleImage.xbx is the XBE's title image (%u bytes)", static_cast<unsigned>(titleImage.size()));
    Report(!saveImage.empty() && saveImage == saveImageFile, "SaveImage.xbx is the XBE's save image (%u bytes)", static_cast<unsigned>(saveImage.size()));
    Report(!ReadFile(folder + "TitleMeta.xbx").empty(), "TitleMeta.xbx is beside them");
    std::string save;
    saves::SaveResult opened = saves::OpenSave("Slot 1", &save);
    Report(opened == saves::SaveResult::SUCCESS && !ReadFile(save + "SaveMeta.xbx").empty(), "a save opens with its SaveMeta.xbx (%s)",
           saves::DescribeSaveResult(opened));
    Report(ReadFile(folder + "TitleImage.xbx") == titleImageFile, "the picture is unchanged by a second call");
    Report(saves::DeleteSave("Slot 1") == saves::SaveResult::SUCCESS, "the save is deleted again");
}

}  // namespace

int main()
{
    status::Start("title_image", 3);
    status::Begin("the sections");
    TestSections();
    status::Begin("the pictures read back");
    TestOwnImages();
    status::Begin("beside the saved data");
    TestSavedData();
    std::printf("title_image: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
