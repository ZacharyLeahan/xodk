// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The lock around the USB host library, which has none of its own: a hub walk, a pad's transfers and a memory unit's
// may come from different threads. Whoever calls the library, or uses a device it owns, holds the lock; a hub walk
// holds it from start to end, so a device cannot go while another thread is starting a transfer on it. It is not held
// while waiting for a bulk or interrupt transfer. The library's interrupt handler runs in a DPC and takes no lock:
// starting a transfer is kept apart from it by usb::Start (host.cpp).

#pragma once

#include <mutex>

namespace xodk::input::usb {

// A thread may take it again while it holds it (a class driver's probe runs inside the hub walk).
[[nodiscard]] std::recursive_mutex &GetHostLock();

}  // namespace xodk::input::usb
