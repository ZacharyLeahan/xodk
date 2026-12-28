// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The pictures an XBE carries for dashboards (title.hpp, "Title images"): its sections found by name, and the image
// file in them read and decoded. An XBE's image header gives its base address (+0x104), the size of its headers
// (+0x108), the number of sections (+0x11C) and the address of the section headers (+0x120); each section header is
// 56 bytes with the section's place and size in the file at +0x0C and +0x10 and the address of its name at +0x14 (the
// XBE format as Caustik's ".XBE File Format" and xboxdevwiki.net's "Xbe" page describe it). The image file is an XPR0
// container (image_file_format.h). DXT1 blocks decode as Microsoft's Direct3D documentation describes them ("Opaque
// and 1-Bit Alpha Textures"): two R5G6B5 colours and sixteen 2-bit indexes a block, the two colours between them at
// thirds when the first is the larger number, else their average and a transparent texel.

#include "title/image_file_format.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <xodk/title/title.hpp>

namespace xodk::title {

namespace {

namespace image = graphics::image;

constexpr uint32_t XBE_MAGIC = 0x48454258;  // "XBEH"
constexpr size_t XBE_FIRST_READ_BYTES = 4 * 1024;
constexpr size_t XBE_HEADER_READ_BYTES = 64 * 1024;
constexpr size_t XBE_BASE_OFFSET = 0x104;
constexpr size_t XBE_HEADERS_SIZE_OFFSET = 0x108;
constexpr size_t XBE_SECTION_COUNT_OFFSET = 0x11C;
constexpr size_t XBE_SECTION_HEADERS_OFFSET = 0x120;
constexpr size_t SECTION_HEADER_BYTES = 56;
constexpr size_t SECTION_FILE_ADDRESS_OFFSET = 0x0C;
constexpr size_t SECTION_FILE_SIZE_OFFSET = 0x10;
constexpr size_t SECTION_NAME_OFFSET = 0x14;

constexpr uint32_t DXT1_BLOCK_BYTES = 8;
constexpr uint32_t BLOCK_SIDE = 4;

uint32_t ReadWord(std::span<const uint8_t> bytes, size_t offset)
{
    uint32_t value = 0;
    if (offset + sizeof(value) <= bytes.size())
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

// Whether the NUL-terminated text at offset in bytes is name.
bool IsNameAt(std::span<const uint8_t> bytes, size_t offset, const char *name)
{
    size_t length = std::strlen(name) + 1;
    return offset < bytes.size() && length <= bytes.size() - offset && std::memcmp(bytes.data() + offset, name, length) == 0;
}

const char *SectionNameOf(TitleImageKind kind)
{
    return kind == TitleImageKind::TITLE ? TITLE_IMAGE_SECTION : SAVE_IMAGE_SECTION;
}

// An R5G6B5 colour as opaque A8R8G8B8, each field's high bits repeated in its low ones.
uint32_t ExpandColor(uint32_t color)
{
    uint32_t red = (color >> 11) & 0x1F;
    uint32_t green = (color >> 5) & 0x3F;
    uint32_t blue = color & 0x1F;
    return 0xFF000000 | ((red << 3 | red >> 2) << 16) | ((green << 2 | green >> 4) << 8) | (blue << 3 | blue >> 2);
}

// The colour (first * firstWeight + second * secondWeight) / (firstWeight + secondWeight), channel by channel, opaque.
uint32_t MixColors(uint32_t first, uint32_t second, uint32_t firstWeight, uint32_t secondWeight)
{
    uint32_t mixed = 0xFF000000;
    for (uint32_t shift = 0; shift < 24; shift += 8) {
        uint32_t channel = (((first >> shift) & 0xFF) * firstWeight + ((second >> shift) & 0xFF) * secondWeight) / (firstWeight + secondWeight);
        mixed |= channel << shift;
    }
    return mixed;
}

// The four colours a DXT1 block's indexes choose from.
void MakeBlockColors(const uint8_t *block, uint32_t (&colors)[4])
{
    uint32_t first = block[0] | block[1] << 8;
    uint32_t second = block[2] | block[3] << 8;
    colors[0] = ExpandColor(first);
    colors[1] = ExpandColor(second);
    if (first > second) {
        colors[2] = MixColors(colors[0], colors[1], 2, 1);
        colors[3] = MixColors(colors[0], colors[1], 1, 2);
    } else {
        colors[2] = MixColors(colors[0], colors[1], 1, 1);
        colors[3] = 0;
    }
}

}  // namespace

bool ReadXbeSection(const char *xbePath, const char *name, size_t maxBytes, std::vector<uint8_t> *bytes)
{
    bytes->clear();
    std::FILE *file = std::fopen(xbePath, "rb");
    if (file == nullptr)
        return false;
    std::vector<uint8_t> headers(XBE_FIRST_READ_BYTES);
    headers.resize(std::fread(headers.data(), 1, headers.size(), file));
    uint32_t base = ReadWord(headers, XBE_BASE_OFFSET);
    size_t headersSize = std::min<size_t>(ReadWord(headers, XBE_HEADERS_SIZE_OFFSET), XBE_HEADER_READ_BYTES);
    bool found = false;
    if (ReadWord(headers, 0) == XBE_MAGIC && headers.size() >= XBE_SECTION_HEADERS_OFFSET + sizeof(uint32_t)) {
        if (headersSize > headers.size() && headers.size() == XBE_FIRST_READ_BYTES) {
            headers.resize(headersSize);
            headers.resize(XBE_FIRST_READ_BYTES + std::fread(headers.data() + XBE_FIRST_READ_BYTES, 1, headersSize - XBE_FIRST_READ_BYTES, file));
        }
        // Addresses in the headers are where the kernel maps them: the file's offset plus the base.
        size_t sectionHeaders = static_cast<size_t>(ReadWord(headers, XBE_SECTION_HEADERS_OFFSET)) - base;
        size_t sectionCount = ReadWord(headers, XBE_SECTION_COUNT_OFFSET);
        for (size_t index = 0; index < sectionCount && !found; index++) {
            size_t header = sectionHeaders + index * SECTION_HEADER_BYTES;
            if (header + SECTION_HEADER_BYTES > headers.size())
                break;
            if (!IsNameAt(headers, static_cast<size_t>(ReadWord(headers, header + SECTION_NAME_OFFSET)) - base, name))
                continue;
            size_t fileSize = ReadWord(headers, header + SECTION_FILE_SIZE_OFFSET);
            if (fileSize == 0 || fileSize > maxBytes)
                break;
            bytes->resize(fileSize);
            found = std::fseek(file, static_cast<long>(ReadWord(headers, header + SECTION_FILE_ADDRESS_OFFSET)), SEEK_SET) == 0
                    && std::fread(bytes->data(), 1, fileSize, file) == fileSize;
        }
    }
    std::fclose(file);
    if (!found)
        bytes->clear();
    return found;
}

bool ReadXbeImageFile(const char *xbePath, TitleImageKind kind, std::vector<uint8_t> *file)
{
    return ReadXbeSection(xbePath, SectionNameOf(kind), MAX_IMAGE_FILE_BYTES, file);
}

bool ParseImageFile(std::span<const uint8_t> file, image::CompressedImage *image)
{
    if (file.size() < image_file::SMALLEST_HEADER_BYTES || ReadWord(file, image_file::MAGIC_OFFSET) != image_file::MAGIC)
        return false;
    size_t headerSize = ReadWord(file, image_file::HEADER_SIZE_OFFSET);
    uint32_t common = ReadWord(file, image_file::ENTRY_COMMON_OFFSET);
    uint32_t format = ReadWord(file, image_file::ENTRY_FORMAT_OFFSET);
    if (((common >> image_file::COMMON_TYPE_SHIFT) & image_file::COMMON_TYPE_MASK) != image_file::COMMON_TYPE_TEXTURE
        || ((format >> image_file::FORMAT_DIMENSIONS_SHIFT) & image_file::FORMAT_NIBBLE_MASK) != image_file::FORMAT_TWO_DIMENSIONS
        || ((format >> image_file::FORMAT_COLOR_SHIFT) & image_file::FORMAT_COLOR_MASK) != image_file::FORMAT_COLOR_DXT1) {
        return false;
    }
    uint32_t width = 1u << ((format >> image_file::FORMAT_WIDTH_SHIFT) & image_file::FORMAT_NIBBLE_MASK);
    uint32_t height = 1u << ((format >> image_file::FORMAT_HEIGHT_SHIFT) & image_file::FORMAT_NIBBLE_MASK);
    size_t blockBytes = static_cast<size_t>(std::max(width, BLOCK_SIDE) / BLOCK_SIDE) * (std::max(height, BLOCK_SIDE) / BLOCK_SIDE) * DXT1_BLOCK_BYTES;
    size_t data = headerSize + ReadWord(file, image_file::ENTRY_DATA_OFFSET);
    if (headerSize < image_file::SMALLEST_HEADER_BYTES || data > file.size() || blockBytes > file.size() - data)
        return false;
    image->width = width;
    image->height = height;
    image->format = image::CompressedFormat::DXT1;
    image->premultipliedAlpha = false;
    image->faceCount = 1;
    image->levelCount = 1;
    image->blocks.assign(file.begin() + data, file.begin() + data + blockBytes);
    return true;
}

bool DecodeImageFile(std::span<const uint8_t> file, image::Image *image)
{
    image::CompressedImage compressed;
    if (!ParseImageFile(file, &compressed))
        return false;
    image->width = compressed.width;
    image->height = compressed.height;
    image->pixels.assign(static_cast<size_t>(compressed.width) * compressed.height, 0);
    const uint8_t *block = compressed.blocks.data();
    for (uint32_t blockTop = 0; blockTop < compressed.height; blockTop += BLOCK_SIDE) {
        for (uint32_t blockLeft = 0; blockLeft < compressed.width; blockLeft += BLOCK_SIDE, block += DXT1_BLOCK_BYTES) {
            uint32_t colors[4];
            MakeBlockColors(block, colors);
            uint32_t indexes = block[4] | block[5] << 8 | block[6] << 16 | static_cast<uint32_t>(block[7]) << 24;
            for (uint32_t texel = 0; texel < BLOCK_SIDE * BLOCK_SIDE; texel++) {
                uint32_t x = blockLeft + texel % BLOCK_SIDE;
                uint32_t y = blockTop + texel / BLOCK_SIDE;
                if (x < compressed.width && y < compressed.height)
                    image->pixels[static_cast<size_t>(y) * compressed.width + x] = colors[(indexes >> (2 * texel)) & 0x3];
            }
        }
    }
    return true;
}

bool ReadXbeImage(const char *xbePath, TitleImageKind kind, image::Image *image)
{
    std::vector<uint8_t> file;
    return ReadXbeImageFile(xbePath, kind, &file) && DecodeImageFile(file, image);
}

}  // namespace xodk::title
