// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Vertices the CPU writes every frame, straight into a stream buffer object (PERFORMANCE.md, 5.15).

#pragma once

#include <GL/gl.h>
#include <cstddef>
#include <cstdint>
#include <xodk.hpp>

namespace god_rays {

// A quad's corners, as texture coordinates.
constexpr float QUAD_CORNERS[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};

struct StreamVertex {
    xodk::math::Vector3 position;
    xodk::math::Vector2 texture;
    uint8_t color[4];  // red, green, blue, alpha
};

struct VertexStream {
    GLuint buffer = 0;
    GLintptr offset = 0;  // of the next batch
};

// Makes the buffer object; false when there is no memory for it.
[[nodiscard]] bool CreateVertexStream(VertexStream &stream);

// Room for the next count vertices, to be written once and in order; nullptr on a GL error. DrawStreamQuads must follow.
[[nodiscard]] StreamVertex *MapVertices(VertexStream &stream, size_t count);

// Draws the count vertices just written as quads.
void DrawStreamQuads(VertexStream &stream, size_t count);

}  // namespace god_rays
