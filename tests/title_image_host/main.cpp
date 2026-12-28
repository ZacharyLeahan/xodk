// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Host tests of a title's pictures (tests/title_image_host/Makefile): the file tools/title_image makes of known
// pictures (its XPR0 header, its size, its DXT1 blocks decoded back to pixels), the default picture, a missing picture,
// the two sections cxbe puts into an XBE made from a small EXE written here, an XBE without pictures, and the title
// module's readers (<xodk/title/title.hpp>, "Title images") on those files and on damaged ones. Each check prints
// "title_image_host: PASS name" or "title_image_host: FAIL name"; the exit status is the number of failures.
//
//     title_image_host TITLE_IMAGE_TOOL CXBE DEFAULT_PICTURE

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <unistd.h>
#include <xodk/title/title.hpp>

#include "title/xbe_sections.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace title = xodk::title;
namespace image = xodk::graphics::image;

namespace {

int failures = 0;
// A folder of this run's own for the files the checks write.
std::filesystem::path folder;
// The programs under test, as the system's command interpreter takes them.
std::string titleImageTool;
std::string cxbe;

// Where a command line sends output nobody reads.
#ifdef _WIN32
const char *const NULL_DEVICE = "NUL";
#else
const char *const NULL_DEVICE = "/dev/null";
#endif

void Check(const std::string &name, bool passed, const std::string &detail = "")
{
    std::printf("title_image_host: %s %s%s%s\n", passed ? "PASS" : "FAIL", name.c_str(), detail.empty() ? "" : ": ", detail.c_str());
    if (!passed)
        failures++;
}

std::string PathOf(const char *name)
{
    return (folder / name).string();
}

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

bool WriteFile(const std::string &path, const std::vector<uint8_t> &bytes)
{
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written;
}

uint32_t WordAt(const std::vector<uint8_t> &bytes, size_t offset)
{
    uint32_t value = 0;
    if (offset + sizeof(value) <= bytes.size())
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

void StoreWord(std::vector<uint8_t> &bytes, size_t offset, uint32_t value)
{
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

std::string Hex(uint32_t value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(value));
    return text;
}

// Whether each colour channel of pixel is within tolerance of wanted (0xRRGGBB) and the pixel is opaque.
bool IsNear(uint32_t pixel, uint32_t wanted, int tolerance)
{
    for (int shift = 0; shift < 24; shift += 8) {
        if (std::abs(static_cast<int>((pixel >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > tolerance)
            return false;
    }
    return (pixel >> 24) == 0xFF;
}

uint32_t PixelAt(const image::Image &picture, uint32_t x, uint32_t y)
{
    return picture.pixels[static_cast<size_t>(y) * picture.width + x];
}

// --- The tool's file

constexpr int TOLERANCE = 12;

// A picture of width x height pixels as a PNG file: its left half red, its right half blue; with a transparent top
// when wanted, its top quarter fully transparent white.
bool WritePicture(const std::string &path, int width, int height, bool transparentTop)
{
    std::vector<uint8_t> rgba;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            bool transparent = transparentTop && y < height / 4;
            bool left = x < width / 2;
            rgba.push_back(transparent ? 255 : left ? 220 : 20);
            rgba.push_back(transparent ? 255 : 30);
            rgba.push_back(transparent ? 255 : left ? 20 : 220);
            rgba.push_back(transparent ? 0 : 255);
        }
    }
    return stbi_write_png(path.c_str(), width, height, 4, rgba.data(), width * 4) != 0;
}

// Runs the tool on picture with options; true when it ended with success.
bool RunTool(const std::string &options, const std::string &picture, const std::string &output, const std::string &errors = NULL_DEVICE)
{
    std::string command = titleImageTool + " " + options + " " + picture + " " + output + " >" + NULL_DEVICE + " 2>" + errors;
    return std::system(command.c_str()) == 0;
}

// The file the tool makes of a picture wider than tall: its XPR0 header, its size, and its texels decoded.
void TestToolFile()
{
    bool written = WritePicture(PathOf("wide.png"), 256, 192, false);
    bool made = written && RunTool("", PathOf("wide.png"), PathOf("wide.xbx"));
    Check("the tool makes a file of a 256 x 192 picture", made);
    std::vector<uint8_t> file = ReadFile(PathOf("wide.xbx"));
    Check("the file is 2048 header bytes and 8192 bytes of DXT1 blocks", file.size() == 2048 + 8192, std::to_string(file.size()));
    Check("the magic is XPR0", WordAt(file, 0) == 0x30525058, Hex(WordAt(file, 0)));
    Check("the total size is the file's", WordAt(file, 4) == file.size(), Hex(WordAt(file, 4)));
    Check("the header size is 2048", WordAt(file, 8) == 2048, Hex(WordAt(file, 8)));
    Check("the entry is one texture with one reference", WordAt(file, 12) == 0x00040001, Hex(WordAt(file, 12)));
    Check("the data offset and the lock word are 0", WordAt(file, 16) == 0 && WordAt(file, 20) == 0);
    Check("the format is a 2D DXT1 texture of one level, 128 x 128", WordAt(file, 24) == 0x07710C29, Hex(WordAt(file, 24)));
    Check("the size word is 0", WordAt(file, 28) == 0, Hex(WordAt(file, 28)));
    Check("the entries end with 0xFFFFFFFF", WordAt(file, 32) == 0xFFFFFFFF, Hex(WordAt(file, 32)));
    bool padded = file.size() >= 2048;
    for (size_t offset = 36; padded && offset < 2048; offset++)
        padded = file[offset] == 0xAD;
    Check("the rest of the header is 0xAD", padded);
    image::Image decoded;
    bool read = title::DecodeImageFile(file, &decoded);
    Check("the file decodes to 128 x 128 pixels", read && decoded.width == 128 && decoded.height == 128 && decoded.pixels.size() == 128 * 128);
    if (!read || decoded.pixels.size() != 128 * 128)
        return;
    // 256 x 192 fits as 128 x 96: 16 black rows above and below it.
    Check("the bars above and below the picture are black", IsNear(PixelAt(decoded, 64, 4), 0x000000, TOLERANCE)
                                                                && IsNear(PixelAt(decoded, 20, 123), 0x000000, TOLERANCE), Hex(PixelAt(decoded, 64, 4)));
    Check("the left half is the picture's red", IsNear(PixelAt(decoded, 20, 64), 0xDC1E14, TOLERANCE) && IsNear(PixelAt(decoded, 50, 20), 0xDC1E14, TOLERANCE),
          Hex(PixelAt(decoded, 20, 64)));
    Check("the right half is the picture's blue",
          IsNear(PixelAt(decoded, 100, 64), 0x141EDC, TOLERANCE) && IsNear(PixelAt(decoded, 80, 108), 0x141EDC, TOLERANCE), Hex(PixelAt(decoded, 100, 64)));
    bool opaque = true;
    for (uint32_t pixel : decoded.pixels)
        opaque = opaque && (pixel >> 24) == 0xFF;
    Check("every texel is opaque", opaque);
    image::CompressedImage blocks;
    Check("the blocks come out as they are in the file", title::ParseImageFile(file, &blocks) && blocks.width == 128 && blocks.height == 128
                                                             && blocks.format == image::CompressedFormat::DXT1 && blocks.levelCount == 1
                                                             && blocks.faceCount == 1 && blocks.blocks.size() == 8192
                                                             && std::memcmp(blocks.blocks.data(), file.data() + 2048, 8192) == 0);
}

// Transparent parts of a picture become black, a taller picture gets bars at its sides, and a save image is 64 x 64.
void TestToolOptions()
{
    bool written = WritePicture(PathOf("tall.png"), 100, 200, true);
    bool made = written && RunTool("--size 64", PathOf("tall.png"), PathOf("tall.xbx"));
    std::vector<uint8_t> file = ReadFile(PathOf("tall.xbx"));
    Check("a 64 x 64 file is 2048 header bytes and 2048 bytes of blocks", made && file.size() == 4096, std::to_string(file.size()));
    Check("its format is a 2D DXT1 texture of one level, 64 x 64", WordAt(file, 24) == 0x06610C29, Hex(WordAt(file, 24)));
    image::Image decoded;
    bool read = title::DecodeImageFile(file, &decoded) && decoded.width == 64 && decoded.height == 64;
    Check("it decodes to 64 x 64 pixels", read);
    if (!read)
        return;
    // 100 x 200 fits as 32 x 64: 16 black columns at each side; its top quarter (16 rows) is transparent.
    Check("the bars beside a tall picture are black",
          IsNear(PixelAt(decoded, 4, 40), 0x000000, TOLERANCE) && IsNear(PixelAt(decoded, 60, 40), 0x000000, TOLERANCE));
    Check("the transparent part is opaque black", IsNear(PixelAt(decoded, 24, 5), 0x000000, TOLERANCE) && IsNear(PixelAt(decoded, 40, 5), 0x000000, TOLERANCE),
          Hex(PixelAt(decoded, 24, 5)));
    Check("the opaque part keeps its colours", IsNear(PixelAt(decoded, 22, 40), 0xDC1E14, TOLERANCE) && IsNear(PixelAt(decoded, 42, 40), 0x141EDC, TOLERANCE),
          Hex(PixelAt(decoded, 22, 40)));
    Check("a side that is no power of two is refused", !RunTool("--size 100", PathOf("tall.png"), PathOf("refused.xbx")));
}

// A picture that is not there, or is no picture, fails with the setting's name in the message and leaves no file.
void TestMissingPicture()
{
    bool failed = !RunTool("--setting XODK_TITLE_IMAGE", PathOf("missing.png"), PathOf("missing.xbx"), PathOf("missing.txt"));
    std::vector<uint8_t> errors = ReadFile(PathOf("missing.txt"));
    std::string message(errors.begin(), errors.end());
    Check("a missing picture fails the tool", failed);
    Check("the message names the setting and the picture", message.find("XODK_TITLE_IMAGE") != std::string::npos
                                                               && message.find("missing.png") != std::string::npos, message);
    Check("no file is left", !std::filesystem::exists(folder / "missing.xbx"));
    bool written = WriteFile(PathOf("text.png"), {'n', 'o', ' ', 'p', 'i', 'c', 't', 'u', 'r', 'e'});
    Check("a file that is no picture fails the tool",
          written && !RunTool("--setting XODK_SAVE_IMAGE", PathOf("text.png"), PathOf("text.xbx"), PathOf("text.txt")));
    errors = ReadFile(PathOf("text.txt"));
    message.assign(errors.begin(), errors.end());
    Check("its message names the setting", message.find("XODK_SAVE_IMAGE") != std::string::npos, message);
}

// The picture a title gets when it names none: the SDK's own, a green ring on black with white and green lettering.
void TestDefaultPicture(const std::string &defaultPicture)
{
    bool made = RunTool("", defaultPicture, PathOf("default.xbx"));
    std::vector<uint8_t> file = ReadFile(PathOf("default.xbx"));
    image::Image decoded;
    bool read = made && title::DecodeImageFile(file, &decoded) && decoded.width == 128 && decoded.height == 128;
    Check("the default picture makes a 128 x 128 file", read && file.size() == 2048 + 8192, std::to_string(file.size()));
    if (!read)
        return;
    int green = 0;
    int white = 0;
    for (uint32_t pixel : decoded.pixels) {
        int red = (pixel >> 16) & 0xFF;
        int greenChannel = (pixel >> 8) & 0xFF;
        int blue = pixel & 0xFF;
        green += greenChannel > 120 && greenChannel > red + 50 && greenChannel > blue + 50;
        white += red > 200 && greenChannel > 200 && blue > 200;
    }
    Check("its corners are black", IsNear(PixelAt(decoded, 2, 2), 0x000000, TOLERANCE) && IsNear(PixelAt(decoded, 125, 125), 0x000000, TOLERANCE));
    Check("it has the ring's and the lettering's green", green > 400, std::to_string(green));
    Check("it has the lettering's white", white > 200, std::to_string(white));
}

// --- The XBE's sections

constexpr uint32_t SECTION_FLAG_PRELOAD = 0x2;
constexpr uint32_t SECTION_FLAG_INSERTED_FILE = 0x8;
constexpr uint32_t XBE_BASE = 0x00010000;
constexpr size_t SECTION_HEADER_BYTES = 56;

// A linked EXE as cxbe reads one: a DOS header that names the PE header's place, the PE header, an optional header,
// and two sections (.text at 0x1000 and .data at 0x2000 from the image base 0x10000), each with a few bytes.
std::vector<uint8_t> MakeExe()
{
    constexpr size_t DOS_HEADER_BYTES = 64;
    constexpr size_t DOS_PE_HEADER_OFFSET = 60;
    constexpr size_t PE_HEADER_BYTES = 24;
    constexpr size_t OPTIONAL_HEADER_BYTES = 224;
    constexpr size_t PE_SECTION_HEADER_BYTES = 40;
    constexpr size_t FIRST_SECTION_FILE_OFFSET = 0x200;
    std::vector<uint8_t> exe(0x600);
    std::memcpy(exe.data(), "MZ", 2);
    StoreWord(exe, DOS_PE_HEADER_OFFSET, DOS_HEADER_BYTES);
    size_t pe = DOS_HEADER_BYTES;
    std::memcpy(exe.data() + pe, "PE\0\0", 4);
    exe[pe + 4] = 0x4C;  // the machine: i386 (0x014C)
    exe[pe + 5] = 0x01;
    exe[pe + 6] = 2;     // sections
    exe[pe + 20] = static_cast<uint8_t>(OPTIONAL_HEADER_BYTES);
    size_t optional = pe + PE_HEADER_BYTES;
    exe[optional] = 0x0B;  // the optional header's magic, 0x010B
    exe[optional + 1] = 0x01;
    StoreWord(exe, optional + 16, 0x1000);        // the entry point
    StoreWord(exe, optional + 28, XBE_BASE);      // the image base
    StoreWord(exe, optional + 32, 0x1000);        // the section alignment
    StoreWord(exe, optional + 36, 0x200);         // the file alignment
    StoreWord(exe, optional + 56, 0x3000);        // the size of the image
    StoreWord(exe, optional + 72, 0x10000);       // the stack reserve
    StoreWord(exe, optional + 92, 16);            // data directories
    const char *const names[] = {".text", ".data"};
    const uint32_t characteristics[] = {0x60000020, 0xC0000040};
    for (size_t index = 0; index < 2; index++) {
        size_t header = optional + OPTIONAL_HEADER_BYTES + index * PE_SECTION_HEADER_BYTES;
        std::memcpy(exe.data() + header, names[index], std::strlen(names[index]));
        StoreWord(exe, header + 8, 0x100);                                                        // the virtual size
        StoreWord(exe, header + 12, static_cast<uint32_t>(0x1000 * (index + 1)));                 // the virtual address
        StoreWord(exe, header + 16, 0x200);                                                       // the size in the file
        StoreWord(exe, header + 20, static_cast<uint32_t>(FIRST_SECTION_FILE_OFFSET + index * 0x200));  // its place in the file
        StoreWord(exe, header + 36, characteristics[index]);
        for (size_t byte = 0; byte < 0x40; byte++)
            exe[FIRST_SECTION_FILE_OFFSET + index * 0x200 + byte] = static_cast<uint8_t>(0x90 + index);
    }
    return exe;
}

// One section of an XBE, from its header.
struct XbeSection {
    std::string name;
    uint32_t flags = 0;
    uint32_t virtualAddress = 0;
    uint32_t virtualSize = 0;
    uint32_t fileAddress = 0;
    uint32_t fileSize = 0;
    bool headerInHeaders = false;  // the section header and the name lie inside the XBE's size of headers
};

std::vector<XbeSection> ListSections(const std::vector<uint8_t> &xbe)
{
    std::vector<XbeSection> sections;
    uint32_t sizeOfHeaders = WordAt(xbe, 0x108);
    uint32_t count = WordAt(xbe, 0x11C);
    size_t headers = WordAt(xbe, 0x120) - XBE_BASE;
    for (uint32_t index = 0; index < count && headers + (index + 1) * SECTION_HEADER_BYTES <= xbe.size(); index++) {
        size_t header = headers + index * SECTION_HEADER_BYTES;
        XbeSection section;
        section.flags = WordAt(xbe, header);
        section.virtualAddress = WordAt(xbe, header + 4);
        section.virtualSize = WordAt(xbe, header + 8);
        section.fileAddress = WordAt(xbe, header + 12);
        section.fileSize = WordAt(xbe, header + 16);
        size_t name = WordAt(xbe, header + 20) - XBE_BASE;
        while (name < xbe.size() && xbe[name] != 0)
            section.name.push_back(static_cast<char>(xbe[name++]));
        section.headerInHeaders = header + SECTION_HEADER_BYTES <= sizeOfHeaders && name < sizeOfHeaders;
        sections.push_back(section);
    }
    return sections;
}

// Runs cxbe on the EXE with options; true when it ended with success.
bool RunCxbe(const std::string &options, const std::string &output)
{
    std::string command = cxbe + " -OUT:" + output + " -TITLE:Pictures -TITLEID:XO-123 " + options + " " + PathOf("small.exe") + " >" + NULL_DEVICE
                          + " 2>" + NULL_DEVICE;
    return std::system(command.c_str()) == 0;
}

// The two pictures go into the XBE as the last two sections, flagged inserted file and not preload, each byte kept,
// their headers and names inside the XBE's headers; the EXE's own sections stay as without them.
void TestXbeSections()
{
    bool ready = WriteFile(PathOf("small.exe"), MakeExe()) && RunTool("", PathOf("wide.png"), PathOf("title.xbx"))
                 && RunTool("--size 64", PathOf("tall.png"), PathOf("save.xbx"));
    Check("an EXE and two picture files to build from", ready);
    bool built = ready && RunCxbe("-TITLEIMAGE:" + PathOf("title.xbx") + " -SAVEIMAGE:" + PathOf("save.xbx"), PathOf("pictures.xbe"));
    bool plainBuilt = ready && RunCxbe("", PathOf("plain.xbe"));
    Check("cxbe builds an XBE with both pictures and one without", built && plainBuilt);
    std::vector<uint8_t> xbe = ReadFile(PathOf("pictures.xbe"));
    std::vector<uint8_t> plain = ReadFile(PathOf("plain.xbe"));
    std::vector<uint8_t> titleFile = ReadFile(PathOf("title.xbx"));
    std::vector<uint8_t> saveFile = ReadFile(PathOf("save.xbx"));
    std::vector<XbeSection> sections = ListSections(xbe);
    std::vector<XbeSection> plainSections = ListSections(plain);
    Check("the XBE without pictures has the EXE's two sections", plainSections.size() == 2, std::to_string(plainSections.size()));
    Check("the XBE with pictures has two more, at the end of the table",
          sections.size() == 4 && sections[0].name == ".text" && sections[1].name == ".data" && sections[2].name == "$$XTIMAGE"
              && sections[3].name == "$$XSIMAGE",
          std::to_string(sections.size()));
    if (sections.size() != 4 || plainSections.size() != 2)
        return;
    bool sameSections = true;
    for (size_t index = 0; index < 2; index++) {
        const XbeSection &with = sections[index];
        const XbeSection &without = plainSections[index];
        sameSections = sameSections && with.flags == without.flags && with.virtualAddress == without.virtualAddress && with.virtualSize == without.virtualSize
                       && with.fileAddress == without.fileAddress && with.fileSize == without.fileSize && (with.flags & SECTION_FLAG_PRELOAD) != 0;
    }
    Check("the EXE's sections are where they are without pictures, preloaded", sameSections);
    const XbeSection &titleSection = sections[2];
    const XbeSection &saveSection = sections[3];
    Check("the picture sections are flagged inserted file alone",
          titleSection.flags == SECTION_FLAG_INSERTED_FILE && saveSection.flags == SECTION_FLAG_INSERTED_FILE,
          Hex(titleSection.flags) + " " + Hex(saveSection.flags));
    Check("their sizes are the files'", titleSection.fileSize == titleFile.size() && titleSection.virtualSize == titleFile.size()
                                            && saveSection.fileSize == saveFile.size() && saveSection.virtualSize == saveFile.size(),
          std::to_string(titleSection.fileSize) + " " + std::to_string(saveSection.fileSize));
    Check("their addresses are page-aligned and follow the section before",
          titleSection.virtualAddress % 0x1000 == 0 && saveSection.virtualAddress % 0x1000 == 0
              && titleSection.virtualAddress >= sections[1].virtualAddress + sections[1].virtualSize
              && saveSection.virtualAddress >= titleSection.virtualAddress + titleSection.virtualSize,
          Hex(titleSection.virtualAddress) + " " + Hex(saveSection.virtualAddress));
    Check("their places in the file are page-aligned and inside it", titleSection.fileAddress % 0x1000 == 0 && saveSection.fileAddress % 0x1000 == 0
                                                                        && saveSection.fileAddress + saveSection.fileSize <= xbe.size());
    // No two sections share addresses in memory or bytes in the file, the EXE's and the pictures' alike.
    std::string overlaps;
    for (size_t first = 0; first < sections.size(); first++) {
        for (size_t second = first + 1; second < sections.size(); second++) {
            const XbeSection &one = sections[first];
            const XbeSection &other = sections[second];
            bool inMemory = one.virtualAddress < other.virtualAddress + other.virtualSize && other.virtualAddress < one.virtualAddress + one.virtualSize;
            bool inFile = one.fileSize != 0 && other.fileSize != 0 && one.fileAddress < other.fileAddress + other.fileSize
                          && other.fileAddress < one.fileAddress + one.fileSize;
            if (inMemory || inFile)
                overlaps += one.name + "/" + other.name + (inMemory ? " in memory " : " in the file ");
        }
    }
    Check("no two sections overlap, in memory or in the file", overlaps.empty(), overlaps);
    bool inHeaders = true;
    for (const XbeSection &section : sections)
        inHeaders = inHeaders && section.headerInHeaders;
    Check("every section header and name lies inside the size of headers, which fits a page", inHeaders && WordAt(xbe, 0x108) <= 0x1000,
          Hex(WordAt(xbe, 0x108)));
    Check("the size of the image covers the last section", WordAt(xbe, 0x10C) >= saveSection.virtualAddress + saveSection.virtualSize - XBE_BASE,
          Hex(WordAt(xbe, 0x10C)));
    Check("the title image's bytes are the file's", titleSection.fileAddress + titleFile.size() <= xbe.size()
                                                        && std::memcmp(xbe.data() + titleSection.fileAddress, titleFile.data(), titleFile.size()) == 0);
    Check("the save image's bytes are the file's", saveSection.fileAddress + saveFile.size() <= xbe.size()
                                                       && std::memcmp(xbe.data() + saveSection.fileAddress, saveFile.data(), saveFile.size()) == 0);
    Check("the entry point is as without pictures", WordAt(xbe, 0x128) == WordAt(plain, 0x128), Hex(WordAt(xbe, 0x128)));
    Check("a picture file that is not there fails cxbe", !RunCxbe("-TITLEIMAGE:" + PathOf("nothing.xbx"), PathOf("failed.xbe")));
}

// --- Reading back

// The readers on the XBEs built above: the picture as pixels, its file as it went in, a section by its name, and what
// an XBE without pictures or a file that is no XBE gives.
void TestReadBack()
{
    std::string xbe = PathOf("pictures.xbe");
    std::string plain = PathOf("plain.xbe");
    std::vector<uint8_t> titleFile = ReadFile(PathOf("title.xbx"));
    std::vector<uint8_t> saveFile = ReadFile(PathOf("save.xbx"));
    image::Image fromFile;
    image::Image fromXbe;
    bool read = title::DecodeImageFile(titleFile, &fromFile) && title::ReadXbeImage(xbe.c_str(), title::TitleImageKind::TITLE, &fromXbe);
    Check("the XBE's title image reads back as the file's 128 x 128 pixels", read && fromXbe.width == 128 && fromXbe.height == 128
                                                                                && fromXbe.pixels == fromFile.pixels);
    image::Image save;
    Check("the XBE's save image reads back as 64 x 64 pixels", title::ReadXbeImage(xbe.c_str(), title::TitleImageKind::SAVE, &save) && save.width == 64
                                                                   && save.height == 64 && IsNear(PixelAt(save, 22, 40), 0xDC1E14, TOLERANCE));
    std::vector<uint8_t> file;
    Check("the title image's file reads back whole", title::ReadXbeImageFile(xbe.c_str(), title::TitleImageKind::TITLE, &file) && file == titleFile);
    Check("the save image's file reads back whole", title::ReadXbeImageFile(xbe.c_str(), title::TitleImageKind::SAVE, &file) && file == saveFile);
    std::vector<uint8_t> text;
    using title::SectionResult;
    Check("a section of the EXE reads back by its name", title::ReadXbeSection(xbe.c_str(), ".text", 4096, &text) == SectionResult::SUCCESS
                                                             && text.size() >= 0x40 && text[0] == 0x90
                                                             && text[0x3F] == 0x90);
    Check("a section larger than the caller's limit is refused",
          title::ReadXbeSection(xbe.c_str(), "$$XTIMAGE", 4096, &file) == SectionResult::TOO_LARGE && file.empty());
    Check("a name is compared whole",
          title::ReadXbeSection(xbe.c_str(), "$$XTIMAG", 65536, &file) == SectionResult::NO_SUCH_SECTION
              && title::ReadXbeSection(xbe.c_str(), "$$XTIMAGES", 65536, &file) == SectionResult::NO_SUCH_SECTION);
    image::Image kept;
    kept.width = 7;
    Check("an XBE without pictures has none", !title::ReadXbeImageFile(plain.c_str(), title::TitleImageKind::TITLE, &file) && file.empty()
                                                  && !title::ReadXbeImage(plain.c_str(), title::TitleImageKind::SAVE, &kept) && kept.width == 7);
    Check("a missing file has none", !title::ReadXbeImage(PathOf("nothing.xbe").c_str(), title::TitleImageKind::TITLE, &kept) && kept.width == 7);
    Check("a file that is no XBE has none", !title::ReadXbeImage(PathOf("title.xbx").c_str(), title::TitleImageKind::TITLE, &kept) && kept.width == 7);
    std::vector<uint8_t> cut = ReadFile(xbe);
    cut.resize(0x150);
    Check("an XBE cut short in its headers has none", WriteFile(PathOf("cut.xbe"), cut)
                                                          && !title::ReadXbeImage(PathOf("cut.xbe").c_str(), title::TitleImageKind::TITLE, &kept));
}

// --- Files carried inside the XBE

// A file's bytes for a test: count of them, each from its place and a seed.
std::vector<uint8_t> MakeBytes(size_t count, uint8_t seed)
{
    std::vector<uint8_t> bytes(count);
    for (size_t index = 0; index < count; index++)
        bytes[index] = static_cast<uint8_t>(seed + index * 7 + index / 251);
    return bytes;
}

// cxbe's INSERTFILE puts any file into the XBE as a section of the name given: at the end of the table, flagged
// inserted file and not preload, apart from every other section, every byte kept; the section reads back from the
// file by its name, and a read says what is wrong when the file is another, was replaced, is cut short or is no XBE.
void TestInsertedFiles()
{
    using title::SectionResult;
    std::vector<uint8_t> roots = MakeBytes(200'003, 11);
    std::vector<uint8_t> notes = MakeBytes(77, 200);
    bool ready = WriteFile(PathOf("roots.pem"), roots) && WriteFile(PathOf("notes.txt"), notes);
    std::string options = "-TITLEIMAGE:" + PathOf("title.xbx") + " -INSERTFILE:ca_bundle=" + PathOf("roots.pem") + " -INSERTFILE:notes=" + PathOf("notes.txt");
    bool built = ready && RunCxbe(options, PathOf("files.xbe"));
    Check("cxbe builds an XBE with a picture and two inserted files", built);
    std::vector<uint8_t> xbe = ReadFile(PathOf("files.xbe"));
    std::vector<XbeSection> sections = ListSections(xbe);
    Check("the files are the last sections, after the picture, in the order given",
          sections.size() == 5 && sections[2].name == "$$XTIMAGE" && sections[3].name == "ca_bundle" && sections[4].name == "notes",
          std::to_string(sections.size()));
    if (sections.size() != 5)
        return;
    bool insertedAlone = sections[3].flags == SECTION_FLAG_INSERTED_FILE && sections[4].flags == SECTION_FLAG_INSERTED_FILE;
    Check("they are flagged inserted file alone: not preloaded", insertedAlone && (sections[3].flags & SECTION_FLAG_PRELOAD) == 0);
    Check("their sizes are the files', their addresses page-aligned", sections[3].fileSize == roots.size() && sections[3].virtualSize == roots.size()
                                                                         && sections[4].fileSize == notes.size() && sections[3].virtualAddress % 0x1000 == 0
                                                                         && sections[4].virtualAddress % 0x1000 == 0 && sections[3].fileAddress % 0x1000 == 0);
    std::string overlaps;
    bool inHeaders = true;
    for (size_t first = 0; first < sections.size(); first++) {
        inHeaders = inHeaders && sections[first].headerInHeaders;
        for (size_t second = first + 1; second < sections.size(); second++) {
            const XbeSection &one = sections[first];
            const XbeSection &other = sections[second];
            bool inMemory = one.virtualAddress < other.virtualAddress + other.virtualSize && other.virtualAddress < one.virtualAddress + one.virtualSize;
            bool inFile = one.fileSize != 0 && other.fileSize != 0 && one.fileAddress < other.fileAddress + other.fileSize
                          && other.fileAddress < one.fileAddress + one.fileSize;
            if (inMemory || inFile)
                overlaps += one.name + "/" + other.name + " ";
        }
    }
    Check("no two sections overlap, in memory or in the file", overlaps.empty(), overlaps);
    Check("every section header and name lies inside the size of headers", inHeaders, Hex(WordAt(xbe, 0x108)));
    Check("the size of the image covers the last section", WordAt(xbe, 0x10C) >= sections[4].virtualAddress + sections[4].virtualSize - XBE_BASE);
    Check("the first file's bytes are the file's", sections[3].fileAddress + roots.size() <= xbe.size()
                                                       && std::memcmp(xbe.data() + sections[3].fileAddress, roots.data(), roots.size()) == 0);
    std::vector<uint8_t> read;
    Check("a file reads back by its section's name, byte for byte",
          title::ReadXbeSection(PathOf("files.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::SUCCESS && read == roots);
    Check("and so does the other", title::ReadXbeSection(PathOf("files.xbe").c_str(), "notes", 1 << 20, &read) == SectionResult::SUCCESS && read == notes);
    Check("a file larger than the caller's limit is refused, and nothing of it given",
          title::ReadXbeSection(PathOf("files.xbe").c_str(), "ca_bundle", 100'000, &read) == SectionResult::TOO_LARGE && read.empty());
    Check("a name used twice is refused",
          !RunCxbe("-INSERTFILE:notes=" + PathOf("notes.txt") + " -INSERTFILE:notes=" + PathOf("roots.pem"), PathOf("twice.xbe")));
    Check("a name of an EXE section is refused", !RunCxbe("-INSERTFILE:.text=" + PathOf("notes.txt"), PathOf("clash.xbe")));
    Check("a name longer than 15 characters is refused", !RunCxbe("-INSERTFILE:a_name_too_long_1=" + PathOf("notes.txt"), PathOf("long.xbe")));
    Check("a file that is not there is refused", !RunCxbe("-INSERTFILE:notes=" + PathOf("nothing.txt"), PathOf("nofile.xbe")));

    // An XBE without the file: the read says so.
    Check("an XBE built without the file has no such section",
          title::ReadXbeSection(PathOf("plain.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::NO_SUCH_SECTION && read.empty());
    // The file replaced by another build, whose section lies elsewhere and holds other bytes: the read is of the file
    // as it is now.
    std::vector<uint8_t> newer = MakeBytes(150'001, 99);
    bool replaced = WriteFile(PathOf("roots.pem"), newer)
                    && RunCxbe("-INSERTFILE:notes=" + PathOf("notes.txt") + " -INSERTFILE:ca_bundle=" + PathOf("roots.pem"), PathOf("files.xbe"));
    std::vector<XbeSection> newSections = ListSections(ReadFile(PathOf("files.xbe")));
    bool moved = newSections.size() == 4 && newSections[3].name == "ca_bundle" && newSections[3].fileAddress != sections[3].fileAddress;
    Check("the XBE replaced by one whose section lies elsewhere", replaced && moved);
    Check("reads back as the new file's bytes", title::ReadXbeSection(PathOf("files.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::SUCCESS
                                                    && read == newer);
    // Replaced by a build without the file.
    bool withoutIt = RunCxbe("", PathOf("files.xbe"));
    Check("replaced by a build without it, the section is not there",
          withoutIt && title::ReadXbeSection(PathOf("files.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::NO_SUCH_SECTION);
    // Cut short: in the section, and in the headers.
    std::vector<uint8_t> whole = xbe;
    std::vector<uint8_t> cut(whole.begin(), whole.begin() + sections[3].fileAddress + 1000);
    Check("a file that ends inside the section is truncated, and nothing of it given",
          WriteFile(PathOf("cut.xbe"), cut) && title::ReadXbeSection(PathOf("cut.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::TRUNCATED
              && read.empty());
    cut.resize(0x100);
    Check("a file that ends inside its headers is no XBE",
          WriteFile(PathOf("cut.xbe"), cut) && title::ReadXbeSection(PathOf("cut.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::NOT_AN_XBE);
    Check("a file that is no XBE",
          title::ReadXbeSection(PathOf("roots.pem").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::NOT_AN_XBE && read.empty());
    Check("an empty file is no XBE", WriteFile(PathOf("empty.xbe"), {})
                                         && title::ReadXbeSection(PathOf("empty.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::NOT_AN_XBE);
    Check("a file that is not there cannot be opened",
          title::ReadXbeSection(PathOf("nothing.xbe").c_str(), "ca_bundle", 1 << 20, &read) == SectionResult::CANNOT_OPEN);
    // A file that changes while it is read (its headers differ after the section was read): nothing is given.
    int reads = 0;
    title::XbeReader changing = [&whole, &reads](uint64_t offset, void *buffer, size_t size) {
        if (offset + size > whole.size())
            return false;
        std::memcpy(buffer, whole.data() + offset, size);
        // The third read is the headers again: another file's by then.
        if (++reads == 3)
            static_cast<uint8_t *>(buffer)[0x114] ^= 0xFF;
        return true;
    };
    SectionResult changed = title::ReadSectionThrough(changing, whole.size(), "ca_bundle", 1 << 20, &read);
    Check("a file replaced while it is read gives nothing", changed == SectionResult::CHANGED && read.empty() && reads == 3);
    Check("every result has words", std::string(title::DescribeSectionResult(SectionResult::NO_SUCH_SECTION)) == "the XBE has no such section"
                                        && std::string(title::DescribeSectionResult(SectionResult::CHANGED)) == "the file changed while it was read");
}

// Image files that are not what the readers take, and DXT1 blocks whose texels are known exactly.
void TestImageFiles()
{
    std::vector<uint8_t> good = ReadFile(PathOf("title.xbx"));
    image::Image kept;
    kept.width = 7;
    image::CompressedImage blocks;
    Check("an empty file is refused", !title::DecodeImageFile({}, &kept) && kept.width == 7);
    std::vector<uint8_t> damaged = good;
    damaged[0] = 'Y';
    Check("another magic is refused", !title::DecodeImageFile(damaged, &kept) && !title::ParseImageFile(damaged, &blocks));
    damaged = good;
    damaged.resize(2048 + 8191);
    Check("a file one byte short of its blocks is refused", !title::DecodeImageFile(damaged, &kept));
    damaged = good;
    StoreWord(damaged, 24, 0x07710629);
    Check("a texture that is not DXT1 is refused", !title::DecodeImageFile(damaged, &kept));
    damaged = good;
    StoreWord(damaged, 12, 0x00000001);
    Check("an entry that is no texture is refused", !title::DecodeImageFile(damaged, &kept));
    damaged = good;
    StoreWord(damaged, 8, 0x7FFFFFFF);
    Check("a header size beyond the file is refused", !title::DecodeImageFile(damaged, &kept) && kept.width == 7);

    // A 4 x 4 texture of one block: 36 header bytes and 8 bytes.
    std::vector<uint8_t> small(44);
    StoreWord(small, 0, 0x30525058);
    StoreWord(small, 4, 44);
    StoreWord(small, 8, 36);
    StoreWord(small, 12, 0x00040001);
    StoreWord(small, 24, 0x02210C29);
    StoreWord(small, 32, 0xFFFFFFFF);
    // Colour 0 pure red (0xF800), colour 1 pure blue (0x001F): four colours. Texels 0 to 3 take indexes 0, 1, 2, 3.
    const uint8_t fourColours[8] = {0x00, 0xF8, 0x1F, 0x00, 0xE4, 0x00, 0x00, 0x00};
    std::memcpy(small.data() + 36, fourColours, 8);
    image::Image decoded;
    bool read = title::DecodeImageFile(small, &decoded) && decoded.width == 4 && decoded.height == 4;
    Check("a block of four colours decodes to its two colours and the thirds between them",
          read && decoded.pixels[0] == 0xFFFF0000 && decoded.pixels[1] == 0xFF0000FF && decoded.pixels[2] == 0xFFAA0055 && decoded.pixels[3] == 0xFF5500AA
              && decoded.pixels[4] == 0xFFFF0000,
          read ? Hex(decoded.pixels[2]) + " " + Hex(decoded.pixels[3]) : "not read");
    // The same colours the other way round: three colours and a transparent texel.
    const uint8_t threeColours[8] = {0x1F, 0x00, 0x00, 0xF8, 0xE4, 0x00, 0x00, 0x00};
    std::memcpy(small.data() + 36, threeColours, 8);
    read = title::DecodeImageFile(small, &decoded);
    Check("a block of three colours decodes to their average and a transparent texel",
          read && decoded.pixels[0] == 0xFF0000FF && decoded.pixels[1] == 0xFFFF0000 && decoded.pixels[2] == 0xFF7F007F && decoded.pixels[3] == 0x00000000,
          read ? Hex(decoded.pixels[2]) + " " + Hex(decoded.pixels[3]) : "not read");
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc != 4) {
        std::fprintf(stderr, "usage: title_image_host TITLE_IMAGE_TOOL CXBE DEFAULT_PICTURE\n");
        return 2;
    }
    titleImageTool = std::filesystem::path(argv[1]).make_preferred().string();
    cxbe = std::filesystem::path(argv[2]).make_preferred().string();
    folder = std::filesystem::temp_directory_path() / ("title_image_host_" + std::to_string(getpid()));
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    if (!std::filesystem::create_directories(folder, error)) {
        std::printf("title_image_host: FAIL a temporary folder for the files\n");
        return 1;
    }
    TestToolFile();
    TestToolOptions();
    TestMissingPicture();
    TestDefaultPicture(std::filesystem::path(argv[3]).string());
    TestXbeSections();
    TestReadBack();
    TestInsertedFiles();
    TestImageFiles();
    std::filesystem::remove_all(folder, error);
    std::printf("title_image_host: done, %d failed\n", failures);
    return failures;
}
