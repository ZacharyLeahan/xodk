// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The layout of a title image or save image file: one texture in an XPR0 container, as an XBE's sections "$$XTIMAGE"
// and "$$XSIMAGE" and the files TitleImage.xbx and SaveImage.xbx hold it. The reader (src/title/xbe_images.cpp) and the
// build machine's writer (tools/title_image) share it. The container is as xboxdevwiki.net's "XPR" page describes it:
// the file header (magic, total size, header size), one resource entry, the end marker, padding up to the header size,
// then the texture's data. The entry's format word is the value of the GPU's NV097_SET_TEXTURE_FORMAT method.

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::title::image_file {

constexpr uint32_t MAGIC = 0x30525058;  // "XPR0"
// The header and the resource entries take one block of this size; unused bytes hold PADDING_BYTE.
constexpr uint32_t HEADER_BYTES = 2048;
constexpr uint8_t PADDING_BYTE = 0xAD;
constexpr uint32_t END_OF_ENTRIES = 0xFFFFFFFF;

// Byte offsets in the file.
constexpr size_t MAGIC_OFFSET = 0;
constexpr size_t TOTAL_SIZE_OFFSET = 4;   // the whole file's bytes
constexpr size_t HEADER_SIZE_OFFSET = 8;  // where the data starts
constexpr size_t ENTRY_COMMON_OFFSET = 12;
constexpr size_t ENTRY_DATA_OFFSET = 16;  // the texture's offset in the data: 0, it is the only one
constexpr size_t ENTRY_LOCK_OFFSET = 20;
constexpr size_t ENTRY_FORMAT_OFFSET = 24;
constexpr size_t ENTRY_SIZE_OFFSET = 28;  // 0 for a texture whose sides are powers of two
constexpr size_t END_OF_ENTRIES_OFFSET = 32;
constexpr size_t SMALLEST_HEADER_BYTES = 36;

// The entry's common word: a reference count of 1 in its low 16 bits, the resource type in the three bits above.
constexpr uint32_t COMMON_TYPE_SHIFT = 16;
constexpr uint32_t COMMON_TYPE_MASK = 0x7;
constexpr uint32_t COMMON_TYPE_TEXTURE = 4;
constexpr uint32_t COMMON_REFERENCE_COUNT = 1;

// The entry's format word.
constexpr uint32_t FORMAT_CONTEXT_DMA_A = 0x1;
constexpr uint32_t FORMAT_BORDER_SOURCE_COLOR = 0x8;
constexpr uint32_t FORMAT_DIMENSIONS_SHIFT = 4;
constexpr uint32_t FORMAT_COLOR_SHIFT = 8;
constexpr uint32_t FORMAT_LEVELS_SHIFT = 16;
constexpr uint32_t FORMAT_WIDTH_SHIFT = 20;   // the base-two logarithm of the width
constexpr uint32_t FORMAT_HEIGHT_SHIFT = 24;  // and of the height
constexpr uint32_t FORMAT_NIBBLE_MASK = 0xF;
constexpr uint32_t FORMAT_COLOR_MASK = 0xFF;
constexpr uint32_t FORMAT_COLOR_DXT1 = 0x0C;
constexpr uint32_t FORMAT_TWO_DIMENSIONS = 2;

// The format word of a 2D DXT1 texture of one level, its sides two to the power of widthExponent and heightExponent.
constexpr uint32_t MakeFormat(uint32_t widthExponent, uint32_t heightExponent)
{
    return FORMAT_CONTEXT_DMA_A | FORMAT_BORDER_SOURCE_COLOR | (FORMAT_TWO_DIMENSIONS << FORMAT_DIMENSIONS_SHIFT)
           | (FORMAT_COLOR_DXT1 << FORMAT_COLOR_SHIFT) | (1u << FORMAT_LEVELS_SHIFT) | (widthExponent << FORMAT_WIDTH_SHIFT)
           | (heightExponent << FORMAT_HEIGHT_SHIFT);
}

}  // namespace xodk::title::image_file
