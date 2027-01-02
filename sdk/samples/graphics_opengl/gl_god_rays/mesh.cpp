// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Meshes: splitting them, moving them into buffer objects and drawing them (mesh.hpp).

#include "mesh.hpp"

#include <GL/glext.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace god_rays {

using xodk::math::Vector2;
using xodk::math::Vector3;

namespace {

// A box that grows around points.
class Bounds {
public:
    explicit Bounds(Vector3 point) : low(point), high(point) {}

    void Add(Vector3 point)
    {
        low = Vector3{std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = Vector3{std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }

    Vector3 GetMiddle() const
    {
        return (low + high) * 0.5f;
    }

    // Of the sphere through the box's corners.
    float GetRadius() const
    {
        return xodk::math::Length(high - low) * 0.5f;
    }

private:
    Vector3 low;
    Vector3 high;
};

// A triangle or quad while its mesh is split: its square of the forest, its place in the mesh and the sphere around it.
struct Piece {
    int block;
    uint32_t index;
    Vector3 middle;
    float radius;
};

// A block in view, and how far from the camera it begins.
struct VisibleBlock {
    float distance;
    const Block *block;
};

// Lists a mesh's triangles or quads in the order they have.
std::vector<Piece> ListPieces(const Mesh &mesh, bool indexed, size_t corners)
{
    constexpr float BLOCK_SIZE = 14.0f;
    constexpr int BLOCKS_ACROSS = 32;
    std::vector<Piece> pieces((indexed ? mesh.indices.size() : mesh.vertices.size()) / corners);
    for (size_t index = 0; index < pieces.size(); index++) {
        auto getPosition = [&](size_t corner) {
            size_t place = index * corners + corner;
            return mesh.vertices[indexed ? mesh.indices[place] : place].position;
        };
        Bounds bounds(getPosition(0));
        for (size_t corner = 1; corner < corners; corner++)
            bounds.Add(getPosition(corner));
        Vector3 middle = bounds.GetMiddle();
        // The offsets keep both numbers positive everywhere in the forest.
        int column = static_cast<int>((middle.x + 140.0f) / BLOCK_SIZE);
        int row = static_cast<int>((70.0f - middle.z) / BLOCK_SIZE);
        pieces[index] = Piece{column + BLOCKS_ACROSS * row, static_cast<uint32_t>(index), middle, bounds.GetRadius()};
    }
    return pieces;
}

void BindMesh(const Mesh &mesh)
{
    glBindBuffer(GL_ARRAY_BUFFER, mesh.vertexBuffer);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, position)));
    glNormalPointer(GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, normal)));
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, texture)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, color)));
    for (GLenum array : {GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_TEXTURE_COORD_ARRAY, GL_COLOR_ARRAY})
        glEnableClientState(array);
    if (mesh.indexBuffer != 0)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.indexBuffer);
}

void UnbindMesh()
{
    for (GLenum array : {GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_TEXTURE_COORD_ARRAY, GL_COLOR_ARRAY})
        glDisableClientState(array);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void DrawMeshPart(const Mesh &mesh, GLint first, GLsizei count)
{
    if (mesh.indexBuffer != 0)
        glDrawElements(mesh.kind, count, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(static_cast<uintptr_t>(first) * sizeof(uint16_t)));
    else
        glDrawArrays(mesh.kind, first, count);
}

}  // namespace

Vertex MakeVertex(Vector3 position, Vector3 normal, Vector2 texture, Vector3 color, float sway)
{
    auto toByte = [](float value) {
        return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f);
    };
    return Vertex{position, normal, texture, {toByte(color.x), toByte(color.y), toByte(color.z), toByte(sway)}};
}

void AddGridIndices(Mesh &mesh, int columns, int rows, bool skipUnderWater)
{
    // In bands a few columns wide, the GPU's vertex cache still holds the row before: each vertex is transformed about once.
    constexpr int BAND = 7;
    for (int band = 0; band < columns; band += BAND) {
        for (int row = 0; row < rows; row++) {
            for (int column = band; column < std::min(band + BAND, columns); column++) {
                int corner = row * (columns + 1) + column;
                int next = corner + columns + 1;
                float highest = std::max({mesh.vertices[corner].position.y, mesh.vertices[corner + 1].position.y, mesh.vertices[next].position.y,
                                          mesh.vertices[next + 1].position.y});
                if (skipUnderWater && highest < -0.1f)
                    continue;
                for (int index : {corner, corner + 1, next, corner + 1, next + 1, next})
                    mesh.indices.push_back(static_cast<uint16_t>(index));
            }
        }
    }
}

void SplitMesh(Mesh &mesh)
{
    bool indexed = !mesh.indices.empty();
    size_t corners = indexed ? 3 : 4;
    std::vector<Piece> pieces = ListPieces(mesh, indexed, corners);
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    auto add = [&](const Piece &piece) {
        for (size_t corner = 0; corner < corners; corner++) {
            if (indexed)
                indices.push_back(mesh.indices[piece.index * corners + corner]);
            else
                vertices.push_back(mesh.vertices[piece.index * corners + corner]);
        }
    };
    for (const Piece &piece : pieces) {
        if (IsEverVisible(piece.middle, piece.radius))
            add(piece);
    }
    mesh.count = static_cast<GLsizei>(indexed ? indices.size() : vertices.size());

    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) {
        return a.block < b.block;
    });
    for (size_t start = 0; start < pieces.size();) {
        size_t end = start;
        Bounds bounds(pieces[start].middle);
        float largest = 0.0f;
        auto first = static_cast<GLint>(indexed ? indices.size() : vertices.size());
        for (; end < pieces.size() && pieces[end].block == pieces[start].block; end++) {
            bounds.Add(pieces[end].middle);
            largest = std::max(largest, pieces[end].radius);
            add(pieces[end]);
        }
        mesh.blocks.push_back(Block{first, static_cast<GLsizei>((end - start) * corners), bounds.GetMiddle(), bounds.GetRadius() + largest});
        start = end;
    }
    if (indexed)
        mesh.indices = std::move(indices);
    else
        mesh.vertices = std::move(vertices);
}

void UploadMesh(Mesh &mesh)
{
    glGenBuffers(1, &mesh.vertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, mesh.vertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(Vertex)), mesh.vertices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (mesh.indices.empty()) {
        mesh.kind = GL_QUADS;
        if (mesh.count == 0)
            mesh.count = static_cast<GLsizei>(mesh.vertices.size());
    } else {
        glGenBuffers(1, &mesh.indexBuffer);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.indexBuffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint16_t)), mesh.indices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        if (mesh.count == 0)
            mesh.count = static_cast<GLsizei>(mesh.indices.size());
    }
    mesh.vertices = {};
    mesh.indices = {};
}

void DrawMesh(const Mesh &mesh)
{
    BindMesh(mesh);
    DrawMeshPart(mesh, 0, mesh.count);
    UnbindMesh();
}

void DrawMeshInView(const Mesh &mesh, const Camera &camera, bool mirrored, const DistanceRange &range)
{
    if (!camera.free) {
        DrawMesh(mesh);
        return;
    }
    std::array<VisibleBlock, 128> visible;
    size_t count = 0;
    for (const Block &block : mesh.blocks) {
        Vector3 center = mirrored ? Vector3{block.center.x, -block.center.y, block.center.z} : block.center;
        float distance = xodk::math::Length(center - camera.eye) - block.radius;
        if (distance >= range.nearest && distance < range.farthest && count < visible.size() && IsInView(camera, center, block.radius))
            visible[count++] = VisibleBlock{distance, &block};
    }
    std::sort(visible.begin(), visible.begin() + count, [](const VisibleBlock &a, const VisibleBlock &b) {
        return a.distance < b.distance;
    });
    BindMesh(mesh);
    for (size_t index = 0; index < count; index++)
        DrawMeshPart(mesh, visible[index].block->first, visible[index].block->count);
    UnbindMesh();
}

}  // namespace god_rays
