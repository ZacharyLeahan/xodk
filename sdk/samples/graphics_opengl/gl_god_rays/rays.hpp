// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// God rays as a screen-space effect, independent of the scene:
//   1. BeginRaySource: the scene is drawn into a 320 x 180 target, its light bright and everything in front of it dark.
//   2. GatherRays: three passes smear that picture away from the sun. Each reads its source four times in one pass (four
//      texture units), at steps of 1/64, 1/16 and 1/4 of the rays' length: 4 x 4 x 4 = 64 samples a pixel.
//   3. CompositeRays: one pass adds the rays to the window and darkens its corners.
// Credit: the effect follows a god rays sample by blueshogun96 (OG Cxbx Dev), of the XboxDev Discord server.

#pragma once

#include "targets.hpp"
#include "vertex_stream.hpp"

#include <xodk.hpp>

namespace god_rays {

struct GodRays {
    Target source;
    Target gathered;  // the rays, after GatherRays
    Target smeared;   // between the passes
    xodk::math::Vector2 sun;  // where the sun was on the screen when they were gathered
};

[[nodiscard]] bool CreateGodRays(GodRays &rays);

// Draws into the source from here on. The combiners expect the light in the secondary colour and how much of it
// reaches the camera in the primary alpha, as the surface programs write them.
void BeginRaySource(const GodRays &rays);

// Smears the source away from the sun, at sun on the screen (0 to 1, outside that when the sun is out of the picture).
void GatherRays(GodRays &rays, xodk::math::Vector2 sun);

// Draws the rays over the window at strength (0 to 1). When they were gathered a frame ago they move along with the sun.
void CompositeRays(const GodRays &rays, VertexStream &stream, float strength, xodk::math::Vector2 sun);

// Fills the window with the source.
void ShowRaySource(const GodRays &rays);

}  // namespace god_rays
