// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The camera: its frustum, its path along the pond, and what it can see.

#pragma once

#include <xodk.hpp>

namespace god_rays {

constexpr int WIDTH = 1280;
constexpr int HEIGHT = 720;
constexpr float HALF_HEIGHT = 0.46f;  // the frustum's half height at distance 1: about 49 degrees
constexpr float HALF_WIDTH = HALF_HEIGHT * WIDTH / HEIGHT;

struct Camera {
    xodk::math::Vector3 eye;
    xodk::math::Matrix4 view;
    bool free = false;  // flown with the controller: anything may come into view
};

// The camera on its path, seconds after the start.
[[nodiscard]] Camera MakePathCamera(float seconds);

// Whether a sphere ever comes into view on the camera's path.
[[nodiscard]] bool IsEverVisible(xodk::math::Vector3 place, float radius);

// Whether a sphere is in the camera's view.
[[nodiscard]] bool IsInView(const Camera &camera, xodk::math::Vector3 center, float radius);

// The direction towards the sun, of length 1.
[[nodiscard]] xodk::math::Vector3 GetSunDirection();

// Where the sun is on the screen, from (0, 0) at the bottom left to (1, 1). The sun must be in front of the camera.
[[nodiscard]] xodk::math::Vector2 ProjectSun(const Camera &camera);

// Loads the frustum as GL's projection matrix and the camera's view as its modelview matrix.
void LoadCamera(const Camera &camera);

}  // namespace god_rays
