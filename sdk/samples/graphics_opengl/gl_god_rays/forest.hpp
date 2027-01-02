// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The forest's geometry: ground, trees, grass, sky, pond and mist.

#pragma once

#include "mesh.hpp"

#include <xodk.hpp>

namespace god_rays {

// The sphere around the pond, whose surface is at height 0.
constexpr xodk::math::Vector3 POND_CENTER{0.3f, 0.0f, -12.2f};
constexpr float POND_RADIUS = 13.0f;

struct Forest {
    Mesh ground;
    Mesh coarseGround;  // for the rays' source, where the ground only hides the sky
    Mesh trunks;
    Mesh leaves;
    Mesh simpleLeaves;  // one card a spray, for the rays' source, the reflection and distant blocks
    Mesh grass;
    Mesh sky;
    Mesh skyAround;  // in every direction, for the free flight
    Mesh water;
    Mesh mist;
};

// Builds every mesh and moves it into buffer objects.
void BuildForest(Forest &forest);

// The ground's height at (x, z); below 0 under the pond.
[[nodiscard]] float GetGroundHeight(float x, float z);

}  // namespace god_rays
