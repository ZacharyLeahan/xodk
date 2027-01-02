// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Meshes in buffer objects. Each holds first what the camera's path ever shows, drawn in one call, then the whole mesh
// in square blocks of the forest, which the free flight culls one by one.

#pragma once

#include "camera.hpp"

#include <GL/gl.h>
#include <cstdint>
#include <vector>
#include <xodk.hpp>

namespace god_rays {

struct Vertex {
    xodk::math::Vector3 position;
    xodk::math::Vector3 normal;
    xodk::math::Vector2 texture;
    uint8_t color[4];  // red, green, blue, and how far the wind moves the vertex
};

// The part of a mesh in one square of the forest, and the sphere around it.
struct Block {
    GLint first;
    GLsizei count;
    xodk::math::Vector3 center;
    float radius;
};

// Indexed triangles, or quads when there are no indices. The arrays are empty once UploadMesh has run.
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<Block> blocks;
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;
    GLenum kind = GL_TRIANGLES;
    GLsizei count = 0;  // indices (or vertices) drawn on the camera's path
};

// The distances from the camera between which DrawMeshInView draws blocks.
struct DistanceRange {
    float nearest = -1000.0f;  // below 0: the camera is inside the block's sphere
    float farthest = 1000.0f;
};

[[nodiscard]] Vertex MakeVertex(xodk::math::Vector3 position, xodk::math::Vector3 normal, xodk::math::Vector2 texture, xodk::math::Vector3 color, float sway);

// Adds the triangles of a grid of (columns + 1) x (rows + 1) vertices. With skipUnderWater, cells below the pond's surface are left out.
void AddGridIndices(Mesh &mesh, int columns, int rows, bool skipUnderWater);

// Orders a mesh's triangles or quads: those the camera's path shows, then all of them again in blocks.
void SplitMesh(Mesh &mesh);

// Moves a mesh into buffer objects and frees its arrays.
void UploadMesh(Mesh &mesh);

// Draws the part the camera's path shows (all of a mesh that was not split).
void DrawMesh(const Mesh &mesh);

// Draws what the camera sees: on its path that part, in free flight the blocks in view within range, near ones first.
// mirrored: the mesh is drawn upside down, for the pond's reflection.
void DrawMeshInView(const Mesh &mesh, const Camera &camera, bool mirrored, const DistanceRange &range);

}  // namespace god_rays
