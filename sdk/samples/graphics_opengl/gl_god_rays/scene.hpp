// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The frame: the rays' source and the pond's reflection on alternate frames, then the forest, the water, the mist, the
// pollen and the rays.

#pragma once

#include "camera.hpp"
#include "forest.hpp"
#include "programs.hpp"
#include "rays.hpp"
#include "targets.hpp"
#include "textures.hpp"
#include "vertex_stream.hpp"

#include <cstdint>
#include <xodk.hpp>
#include <xodk/graphics/gl/frame_statistics.hpp>

namespace god_rays {

struct Scene {
    Forest forest;
    Textures textures;
    Programs programs;
    GodRays rays;
    Target reflection;
    Camera reflectionCamera;  // that drew the reflection
    VertexStream stream;
    xodk::graphics::gl::FrameStatistics *statistics = nullptr;
    uint32_t frame = 0;
};

struct RayOptions {
    float strength = 0.0f;
    bool showSource = false;  // the rays' source in place of the picture
};

// Makes everything the frames need; false, and the reason in the debug output, when something cannot be made.
[[nodiscard]] bool CreateScene(Scene &scene, xodk::graphics::gl::FrameStatistics *statistics);

void DrawScene(Scene &scene, const Camera &camera, const RayOptions &options, float seconds);

}  // namespace god_rays
