// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The status line of a row in the EXTENSIONS tab (extension_text.hpp).

#include "extension_text.hpp"

#include <cstdint>
#include <cstdio>

namespace dash::extension_text {

namespace {

// " (NETWORK + SERIAL)", or empty when neither transport runs.
std::string_view DescribeTransports(uint32_t bits)
{
    bool network = (bits & extensions::GDB_NETWORK) != 0;
    bool serial = (bits & extensions::GDB_SERIAL) != 0;
    if (network && serial)
        return " (NETWORK + SERIAL)";
    if (network)
        return " (NETWORK)";
    return serial ? " (SERIAL)" : "";
}

std::string_view DescribeAttachment(uint32_t bits)
{
    if ((bits & extensions::GDB_ON_SERIAL) != 0)
        return ", GDB ATTACHED OVER SERIAL";
    return (bits & extensions::GDB_ON_NETWORK) != 0 ? ", GDB ATTACHED OVER LAN" : ", GDB ATTACHED";
}

}  // namespace

std::string DescribeStatus(std::string_view stateText, const extensions::Extension &extension)
{
    constexpr uint32_t KILOBYTE = 1024;
    std::string line(stateText);
    uint32_t bits = extension.state & extensions::OWN_BITS;
    char text[24];
    if (extension.name == extensions::DEBUGGER_NAME) {
        line += DescribeTransports(bits);
        if ((bits & extensions::GDB_SERIAL_HOST) != 0)
            line += ", PC ON SERIAL";
        if ((bits & extensions::GDB_WAIT_FOR_GDB) != 0)
            line += ", WAITS FOR GDB";
        if ((bits & extensions::GDB_ATTACHED) != 0)
            line += DescribeAttachment(bits);
    } else if (bits != 0) {
        std::snprintf(text, sizeof(text), ", BITS %08lX", static_cast<unsigned long>(bits));
        line += text;
    }
    if ((extension.state & extensions::LOADED) != 0 && extension.imageSize != 0) {
        std::snprintf(text, sizeof(text), ", %lu KB", static_cast<unsigned long>((extension.imageSize + KILOBYTE - 1) / KILOBYTE));
        line += text;
    }
    return line;
}

}  // namespace dash::extension_text
