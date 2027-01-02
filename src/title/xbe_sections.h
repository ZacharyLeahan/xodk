// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reading a section out of an XBE file through any way of reading the file (xbe_images.cpp): the C library's on a path
// (ReadXbeSection) and the kernel's on the running title's own image (ReadOwnSection, running_title.cpp) share it. It
// builds on the build machine too.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <xodk/title/title.hpp>

namespace xodk::title {

// Reads size bytes at offset of the XBE file into buffer; false when they could not all be read.
using XbeReader = std::function<bool(uint64_t offset, void *buffer, size_t size)>;

// The bytes of the section called name in the XBE file of fileBytes bytes that read reads, as ReadXbeSection gives
// them. Everything comes from the file as it is at the call: its own headers say where the section lies, they are
// checked against the file's size, and they are read once more after the section, so that a file replaced meanwhile
// gives SectionResult::CHANGED and never bytes of two files.
[[nodiscard]] SectionResult ReadSectionThrough(const XbeReader &read, uint64_t fileBytes, const char *name, size_t maxBytes, std::vector<uint8_t> *bytes);

}  // namespace xodk::title
