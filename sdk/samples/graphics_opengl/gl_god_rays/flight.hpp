// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The free flight: the left stick flies, the right stick looks, the triggers go down and up.

#pragma once

#include "camera.hpp"

#include <SDL3/SDL.h>
#include <vector>
#include <xodk.hpp>

namespace god_rays {

struct Flight {
    bool active = false;
    bool invertLook = false;  // stick up looks down
    xodk::math::Vector3 eye;
    xodk::math::Vector3 speed;
    float turn = 0.0f;   // to the right; 0 looks along -z
    float pitch = 0.0f;  // up
    float turnSpeed = 0.0f;
    float pitchSpeed = 0.0f;
};

// Moves the flight by elapsed seconds. It starts, from the path's camera, when a stick or trigger of any controller moves.
void UpdateFlight(Flight &flight, const std::vector<SDL_Gamepad *> &gamepads, const Camera &path, float elapsed);

[[nodiscard]] Camera MakeFlightCamera(const Flight &flight);

}  // namespace god_rays
