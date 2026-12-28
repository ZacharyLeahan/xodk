// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The registration's call on the console (console_registration.hpp has its forms): the console's four values read
// from the kernel, and one HTTPS POST on a thread of its own, so that no frame waits for it. The server's certificate
// is verified against the certificate authorities beside the dash (D:\ca_bundle.pem, which the dash's build puts
// there); without them, or with a certificate that does not verify, nothing of the console is sent. The request's
// text, which holds the console's keys, is wiped as soon as it was sent, and no part of it is logged.

#pragma once

#include <string>
#include <string_view>
#include <vector>
#include "console_registration.hpp"

namespace dash::console_registration {

// A call under way. Made by StartCall; ended by TakeReply or CancelCall.
struct Call;

// Each of the call's waits (the connection, the handshake, the request, the reply) ends after this.
inline constexpr int CALL_WAIT_MILLISECONDS = 15000;

// Starts the call for the service's row with these gamertags; dashVersion goes into the User-Agent. Null when the
// console's serial number, network address or online key could not be read, or there is no memory.
[[nodiscard]] Call *StartCall(const Endpoint &endpoint, const std::vector<std::string> &gamertags, std::string_view dashVersion);

[[nodiscard]] bool IsCallDone(const Call *call);

// The reply of a call that is done, as ParseReply reads it, or how the call failed; the call is freed.
[[nodiscard]] Reply TakeReply(Call *call);

// Lets a call go: its thread ends by itself, within its waits, and its memory is freed by a later FreeEndedCalls.
void CancelCall(Call *call);

// Frees the cancelled calls whose threads have ended. Cheap: called from the frames.
void FreeEndedCalls();

}  // namespace dash::console_registration
