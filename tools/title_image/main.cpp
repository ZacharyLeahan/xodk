// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// title_image: a picture (PNG, JPEG, BMP, TGA, any size) into a title image or save image file, on the build machine:
// one square DXT1 texture in an XPR0 container (src/title/image_file_format.h), which cxbe puts into the XBE as the
// section "$$XTIMAGE" or "$$XSIMAGE" for dashboards to show. xodk.mk runs it for XODK_TITLE_IMAGE and XODK_SAVE_IMAGE.
//
//     title_image [--size SIDE] [--setting NAME] PICTURE OUTPUT.xbx
//
//     --size SIDE      the texture's side in texels, a power of two from 16 to 256: 128 (the default) for a title
//                      image, 64 for a save image
//     --setting NAME   the Makefile setting that names the picture, for the error messages
//
// The picture is scaled to fit the square with its proportions kept (stb_image_resize2: alpha-weighted, in linear
// light), centred, and drawn over black: DXT1 has no alpha a dashboard can rely on, so transparent parts become black
// and soft edges blend into it. The blocks are compressed with the image module's own compressor in its best mode.

#include "graphics/image/image_private.h"
#include "title/image_file_format.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include <stb_image.h>

#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

using namespace xodk::graphics;
namespace image_file = xodk::title::image_file;

namespace {

constexpr int BYTES_PER_PIXEL = 4;
constexpr uint32_t DEFAULT_SIDE = 128;
constexpr uint32_t SMALLEST_SIDE = 16;
constexpr uint32_t LARGEST_SIDE = 256;

// What the command line asks for.
struct Options {
    uint32_t side = DEFAULT_SIDE;
    std::string setting;
    std::string picture;
    std::string output;
};

struct DecodedPixelsFreer {
    void operator()(stbi_uc *pixels) const
    {
        stbi_image_free(pixels);
    }
};

void PrintUsage()
{
    std::fprintf(stderr, "usage: title_image [--size SIDE] [--setting NAME] PICTURE OUTPUT.xbx\n"
                         "Makes a title image or save image file (a square DXT1 texture in an XPR0 container) from a PNG, JPEG,\n"
                         "BMP or TGA picture of any size.\n"
                         "  --size SIDE     the side in texels, a power of two from 16 to 256 (128: a title image, 64: a save image)\n"
                         "  --setting NAME  the Makefile setting that names the picture, for the error messages\n");
}

// The options, or false (with the reason printed) when the command line is not one.
bool ReadOptions(int argc, char **argv, Options *options)
{
    std::vector<std::string> files;
    for (int index = 1; index < argc; index++) {
        std::string_view argument = argv[index];
        if (argument == "--size" && index + 1 < argc) {
            unsigned long side = std::strtoul(argv[++index], nullptr, 10);
            if (side < SMALLEST_SIDE || side > LARGEST_SIDE || !std::has_single_bit(side)) {
                std::fprintf(stderr, "title_image: --size %s is not a power of two from %u to %u\n", argv[index], SMALLEST_SIDE, LARGEST_SIDE);
                return false;
            }
            options->side = static_cast<uint32_t>(side);
        } else if (argument == "--setting" && index + 1 < argc) {
            options->setting = argv[++index];
        } else if (argument.starts_with("--")) {
            if (argument != "--help")
                std::fprintf(stderr, "title_image: unknown option %s\n", argv[index]);
            return false;
        } else {
            files.emplace_back(argument);
        }
    }
    if (files.size() != 2)
        return false;
    options->picture = files[0];
    options->output = files[1];
    return true;
}

// "title_image: " and, when the build named one, the setting the message is about.
std::string MessagePrefix(const Options &options)
{
    return options.setting.empty() ? "title_image: " : "title_image: " + options.setting + ": ";
}

// The picture scaled to fit a square of side texels, centred over black, as opaque A8R8G8B8 pixels; false with the
// reason printed when the picture cannot be read.
bool LoadSquarePicture(const Options &options, image::Image *square)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    std::unique_ptr<stbi_uc, DecodedPixelsFreer> rgba(stbi_load(options.picture.c_str(), &width, &height, &channels, BYTES_PER_PIXEL));
    if (rgba == nullptr) {
        std::fprintf(stderr, "%scannot read the picture %s (%s)\n", MessagePrefix(options).c_str(), options.picture.c_str(), stbi_failure_reason());
        return false;
    }
    int side = static_cast<int>(options.side);
    int fittedWidth = width >= height ? side : std::max(1, (width * side + height / 2) / height);
    int fittedHeight = height >= width ? side : std::max(1, (height * side + width / 2) / width);
    std::vector<uint8_t> fitted(static_cast<size_t>(fittedWidth) * fittedHeight * BYTES_PER_PIXEL);
    if (stbir_resize_uint8_srgb(rgba.get(), width, height, 0, fitted.data(), fittedWidth, fittedHeight, 0, STBIR_RGBA) == nullptr) {
        std::fprintf(stderr, "%scannot scale the picture %s\n", MessagePrefix(options).c_str(), options.picture.c_str());
        return false;
    }
    square->width = options.side;
    square->height = options.side;
    square->pixels.assign(static_cast<size_t>(side) * side, 0xFF000000);
    int left = (side - fittedWidth) / 2;
    int top = (side - fittedHeight) / 2;
    for (int y = 0; y < fittedHeight; y++) {
        for (int x = 0; x < fittedWidth; x++) {
            const uint8_t *texel = fitted.data() + (static_cast<size_t>(y) * fittedWidth + x) * BYTES_PER_PIXEL;
            uint32_t alpha = texel[3];
            uint32_t red = (texel[0] * alpha + 127) / 255;
            uint32_t green = (texel[1] * alpha + 127) / 255;
            uint32_t blue = (texel[2] * alpha + 127) / 255;
            square->pixels[static_cast<size_t>(top + y) * side + left + x] = 0xFF000000 | red << 16 | green << 8 | blue;
        }
    }
    return true;
}

void StoreWord(std::vector<uint8_t> &file, size_t offset, uint32_t value)
{
    for (int byte = 0; byte < 4; byte++)
        file[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
}

// The XPR0 file of a square DXT1 texture of one level: the header block, then the blocks.
std::vector<uint8_t> MakeImageFile(const image::CompressedImage &compressed)
{
    std::vector<uint8_t> file(image_file::HEADER_BYTES, image_file::PADDING_BYTE);
    uint32_t exponent = static_cast<uint32_t>(std::countr_zero(compressed.width));
    StoreWord(file, image_file::MAGIC_OFFSET, image_file::MAGIC);
    StoreWord(file, image_file::TOTAL_SIZE_OFFSET, static_cast<uint32_t>(image_file::HEADER_BYTES + compressed.blocks.size()));
    StoreWord(file, image_file::HEADER_SIZE_OFFSET, image_file::HEADER_BYTES);
    StoreWord(file, image_file::ENTRY_COMMON_OFFSET, image_file::COMMON_REFERENCE_COUNT | image_file::COMMON_TYPE_TEXTURE << image_file::COMMON_TYPE_SHIFT);
    StoreWord(file, image_file::ENTRY_DATA_OFFSET, 0);
    StoreWord(file, image_file::ENTRY_LOCK_OFFSET, 0);
    StoreWord(file, image_file::ENTRY_FORMAT_OFFSET, image_file::MakeFormat(exponent, exponent));
    StoreWord(file, image_file::ENTRY_SIZE_OFFSET, 0);
    StoreWord(file, image_file::END_OF_ENTRIES_OFFSET, image_file::END_OF_ENTRIES);
    file.insert(file.end(), compressed.blocks.begin(), compressed.blocks.end());
    return file;
}

bool WriteFile(const std::string &path, const std::vector<uint8_t> &bytes)
{
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written;
}

}  // namespace

int main(int argc, char **argv)
{
    Options options;
    if (!ReadOptions(argc, argv, &options)) {
        PrintUsage();
        return 2;
    }
    image::Image square;
    if (!LoadSquarePicture(options, &square))
        return 1;
    image::CompressedImage compressed;
    if (!image::Compress(square, image::CompressedFormat::DXT1, image::Mipmaps::NONE, image::CompressionQuality::BEST, &compressed)) {
        std::fprintf(stderr, "%scannot compress the picture %s\n", MessagePrefix(options).c_str(), options.picture.c_str());
        return 1;
    }
    std::vector<uint8_t> file = MakeImageFile(compressed);
    if (!WriteFile(options.output, file)) {
        std::fprintf(stderr, "%scannot write %s\n", MessagePrefix(options).c_str(), options.output.c_str());
        return 1;
    }
    std::printf("%s: %u x %u, DXT1, %zu bytes\n", options.output.c_str(), compressed.width, compressed.height, file.size());
    return 0;
}
