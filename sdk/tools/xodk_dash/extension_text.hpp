// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The status line of a row in the EXTENSIONS tab. Plain text in and out, so it is tested on the PC (tests/xodk_dash_host).

#pragma once

#include "extensions.hpp"

#include <string>
#include <string_view>

namespace dash::extension_text {

// stateText ("LOADED", "DISABLED"), oxos_gdb's transports in brackets, its other bits in words (another extension's in
// hex), and a loaded one's size: "LOADED (NETWORK + SERIAL), GDB ATTACHED OVER LAN, 128 KB".
[[nodiscard]] std::string DescribeStatus(std::string_view stateText, const extensions::Extension &extension);

}  // namespace dash::extension_text
