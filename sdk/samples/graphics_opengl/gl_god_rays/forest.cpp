// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The forest's geometry (forest.hpp). Trees and plants stand where the random sequence puts them.

#include "forest.hpp"

#include "noise.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

namespace god_rays {

using xodk::math::Vector2;
using xodk::math::Vector3;

namespace {

constexpr float PI = std::numbers::pi_v<float>;

struct Tree {
    float x;
    float z;
    float radius;
    float height;
};

// How far (x, z) is from the pond's middle: 1 on its shore.
float GetPondDistance(float x, float z)
{
    float across = (x - POND_CENTER.x) / (6.4f + 1.3f * std::sin(z * 0.35f));
    float along = (z - POND_CENTER.z) / 11.6f;
    return std::sqrt(across * across + along * along);
}

// Places the trees: seven by hand, the others where there is room.
std::vector<Tree> PlaceTrees()
{
    // The ones that frame the picture, and two the sun breaks around.
    std::vector<Tree> trees = {{-6.3f, -2.6f, 0.50f, 21.0f}, {7.6f, -5.5f, 0.46f, 21.0f}, {-8.2f, -14.0f, 0.42f, 20.0f}, {8.6f, -17.0f, 0.44f, 21.0f},
                               {3.0f, -27.5f, 0.40f, 21.0f}, {-3.6f, -30.0f, 0.38f, 20.0f}, {6.6f, -39.0f, 0.42f, 22.0f}};
    for (int attempt = 0; attempt < 900 && trees.size() < 62; attempt++) {
        Tree tree{PickRandom(-36.0f, 36.0f), PickRandom(-88.0f, -6.0f), PickRandom(0.20f, 0.44f), PickRandom(16.0f, 23.0f)};
        bool free = GetPondDistance(tree.x, tree.z) > 1.35f && (std::abs(tree.x) > 5.0f || tree.z < -27.0f);
        for (const Tree &other : trees)
            free = free && std::hypot(tree.x - other.x, tree.z - other.z) > 3.4f;
        if (free)
            trees.push_back(tree);
    }
    // Behind the camera's path, for the free flight.
    SeparateRandom separate(true);
    for (int attempt = 0; attempt < 400 && trees.size() < 84; attempt++) {
        Tree tree{PickRandom(-34.0f, 34.0f), PickRandom(9.0f, 44.0f), PickRandom(0.20f, 0.44f), PickRandom(16.0f, 23.0f)};
        bool free = true;
        for (const Tree &other : trees)
            free = free && std::hypot(tree.x - other.x, tree.z - other.z) > 4.2f;
        if (free)
            trees.push_back(tree);
    }
    // Near ones first, so the depth test hides most of the rest.
    std::sort(trees.begin(), trees.end(), [](const Tree &a, const Tree &b) {
        return a.z > b.z;
    });
    return trees;
}

// A point on a tube's middle line.
struct TubePoint {
    Vector3 center;
    float radius;
    float texture;
};

// A tube through points, its vertices shared between its faces.
void AddTube(Mesh &mesh, const TubePoint *points, int count, int sides)
{
    Vector3 axis = xodk::math::Normalize(points[count - 1].center - points[0].center);
    Vector3 across = xodk::math::Normalize(xodk::math::Cross(axis, std::abs(axis.y) > 0.9f ? Vector3{1.0f, 0.0f, 0.0f} : Vector3{0.0f, 1.0f, 0.0f}));
    Vector3 other = xodk::math::Cross(axis, across);
    auto first = static_cast<int>(mesh.vertices.size());
    for (int point = 0; point < count; point++) {
        for (int side = 0; side <= sides; side++) {
            float place = static_cast<float>(side) / static_cast<float>(sides);
            Vector3 normal = across * std::cos(place * 2.0f * PI) + other * std::sin(place * 2.0f * PI);
            mesh.vertices.push_back(MakeVertex(points[point].center + normal * points[point].radius, normal, Vector2{place * 2.0f, points[point].texture},
                                               Vector3{0.75f, 0.75f, 0.75f}, 0.0f));
        }
    }
    for (int side = 0; side < sides; side++) {
        for (int point = 0; point + 1 < count; point++) {
            int corner = first + point * (sides + 1) + side;
            int above = corner + sides + 1;
            for (int index : {corner, corner + 1, above, corner + 1, above + 1, above})
                mesh.indices.push_back(static_cast<uint16_t>(index));
        }
    }
}

// A card of the leaf or grass texture: corners around center, along right and up.
void AddCard(Mesh &mesh, Vector3 center, Vector3 right, Vector3 up, Vector3 normal, Vector3 color, float lowSway, float highSway)
{
    mesh.vertices.push_back(MakeVertex(center - right - up, normal, Vector2{0.0f, 0.0f}, color, lowSway));
    mesh.vertices.push_back(MakeVertex(center + right - up, normal, Vector2{1.0f, 0.0f}, color, lowSway));
    mesh.vertices.push_back(MakeVertex(center + right + up, normal, Vector2{1.0f, 1.0f}, color, highSway));
    mesh.vertices.push_back(MakeVertex(center - right + up, normal, Vector2{0.0f, 1.0f}, color, highSway));
}

// A random direction, of length 1.
Vector3 PickDirection()
{
    float turn = PickRandom(0.0f, 2.0f * PI);
    float up = PickRandom(-1.0f, 1.0f);
    float flat = std::sqrt(1.0f - up * up);
    return Vector3{flat * std::cos(turn), up, flat * std::sin(turn)};
}

// A leaf card as an octagon (three quads): the texture's corners are empty, and the GPU pays for each pixel it drops.
void AddLeafCard(Mesh &mesh, Vector3 center, Vector3 right, Vector3 up, Vector3 normal, Vector3 color)
{
    constexpr float IN = 0.40f;
    constexpr float OUT = 0.90f;
    constexpr float CORNERS[12][2] = {{-OUT, -IN}, {-IN, -OUT}, {-IN, OUT}, {-OUT, IN}, {-IN, -OUT}, {IN, -OUT},
                                      {IN, OUT}, {-IN, OUT}, {IN, -OUT}, {OUT, -IN}, {OUT, IN}, {IN, OUT}};
    for (const auto &corner : CORNERS) {
        mesh.vertices.push_back(MakeVertex(center + right * corner[0] + up * corner[1], normal, Vector2{0.5f + 0.5f * corner[0], 0.5f + 0.5f * corner[1]},
                                           color, 0.85f));
    }
}

// Adds a spray of leaves at center, lit as part of the crown around crown. kept false only draws its random numbers.
void AddSpray(Forest &forest, Vector3 center, Vector3 crown, float size, int cards = 2, bool kept = true)
{
    // A gap in the leaves where the sun stands, seen from the middle of the camera's path.
    float fromSun = std::acos(std::min(xodk::math::Dot(xodk::math::Normalize(center - Vector3{0.0f, 1.6f, 3.0f}), GetSunDirection()), 1.0f));
    if (PickRandom(0.02f, 0.10f) > fromSun)
        return;
    SeparateRandom separate(!IsEverVisible(center, size * 1.5f));
    Vector3 normal = xodk::math::Normalize(center - crown + Vector3{0.0f, 0.4f, 0.0f});
    float shade = PickRandom(0.55f, 0.95f);
    Vector3 color{shade * PickRandom(0.85f, 1.05f), shade, shade * 0.9f};
    for (int card = 0; card < cards; card++) {
        Vector3 right = PickDirection();
        Vector3 up = xodk::math::Normalize(xodk::math::Cross(right, PickDirection()));
        if (!kept)
            continue;
        if (card == 0)
            AddCard(forest.simpleLeaves, center, right * size * 1.1f, up * size * 1.1f, normal, color, 0.7f, 1.0f);
        if (center.z > -17.0f && center.z < 6.0f)
            AddLeafCard(forest.leaves, center, right * size, up * size, normal, color);
        else
            AddCard(forest.leaves, center, right * size, up * size, normal, color, 0.7f, 1.0f);
    }
}

// Adds a tree: its trunk, branches with sprays on them, and a crown. Distant trees have fewer sides and leaves.
void AddTree(Forest &forest, const Tree &tree)
{
    SeparateRandom separate(tree.z > 8.0f);
    constexpr int POINTS = 7;
    bool isNear = tree.z > -32.0f && tree.z < 8.0f;
    bool isFar = !isNear && (tree.z < -36.0f || tree.z > 8.0f);
    int sides = isNear ? 11 : isFar ? 5 : 7;
    float ground = GetGroundHeight(tree.x, tree.z) - 0.25f;
    Vector2 lean{PickRandom(-0.9f, 0.9f), PickRandom(-0.9f, 0.9f)};
    auto place = [&](float up) {
        return Vector3{tree.x + lean.x * up * up, ground + tree.height * up, tree.z + lean.y * up * up};
    };
    auto radius = [&](float up) {
        return tree.radius * (1.0f - 0.72f * up) + tree.radius * 0.75f * std::exp(-up * 30.0f);
    };
    constexpr float HEIGHTS[POINTS] = {0.0f, 0.03f, 0.08f, 0.25f, 0.5f, 0.75f, 1.0f};
    TubePoint points[POINTS];
    for (int point = 0; point < POINTS; point++)
        points[point] = TubePoint{place(HEIGHTS[point]), radius(HEIGHTS[point]), HEIGHTS[point] * tree.height * 0.3f};
    AddTube(forest.trunks, points, POINTS, sides);
    Vector3 crown = place(0.72f);
    int branches = isNear ? 9 : 5;
    for (int branch = 0; branch < branches; branch++) {
        float up = PickRandom(0.34f, 0.92f);
        float turn = PickRandom(0.0f, 2.0f * PI);
        float reach = PickRandom(2.2f, 4.6f) * (1.15f - up * 0.6f);
        Vector3 from = place(up);
        Vector3 to = from + Vector3{std::cos(turn) * reach, PickRandom(0.3f, 1.8f), std::sin(turn) * reach};
        const TubePoint ends[2] = {{from, radius(up) * 0.42f, 0.0f}, {to, 0.02f, 1.5f}};
        AddTube(forest.trunks, ends, 2, isNear ? 5 : 3);
        for (int spray = 0; spray < 3; spray++) {
            Vector3 center = from + (to - from) * PickRandom(0.45f, 1.1f) + PickDirection() * 0.6f;
            AddSpray(forest, center, crown, PickRandom(0.8f, 1.5f) * (isFar ? 1.25f : 1.0f), isFar ? 1 : 2, !isFar || spray < 2);
        }
    }
    int sprays = isNear ? 13 : 10;
    for (int spray = 0; spray < sprays; spray++) {
        Vector3 away = PickDirection();
        float spread = std::cbrt(PickRandom(0.1f, 1.0f));
        Vector3 center = crown + Vector3{away.x * 3.6f, away.y * tree.height * 0.30f, away.z * 3.6f} * spread;
        AddSpray(forest, center, crown, PickRandom(1.1f, 2.0f) * (isNear ? 1.0f : 1.25f), isNear ? 2 : 1, spray % 5 != 4);
    }
}

// The ground, its light in its vertex colours: the trees' long shadows, which run from the sun towards the camera.
void AddGround(Mesh &mesh, const std::vector<Tree> &trees, int columns, int rows, int rowsBehind)
{
    Vector3 sun = GetSunDirection();
    Vector2 away = Vector2{-sun.x, -sun.z} * (1.0f / std::hypot(sun.x, sun.z));
    for (int row = 0; row <= rows; row++) {
        // Rows are close together near the camera.
        float share = static_cast<float>(std::max(row - rowsBehind, 0)) / static_cast<float>(rows - rowsBehind);
        float z = 7.0f - 105.0f * share * (0.35f + 0.65f * share);
        if (row < rowsBehind)
            z = 7.0f + 48.0f * static_cast<float>(rowsBehind - row) / static_cast<float>(rowsBehind);
        for (int column = 0; column <= columns; column++) {
            float side = static_cast<float>(column) / columns * 2.0f - 1.0f;
            float x = 46.0f * side * (0.3f + 0.7f * std::abs(side));
            float height = GetGroundHeight(x, z);
            Vector3 normal = xodk::math::Normalize(
                Vector3{GetGroundHeight(x - 0.3f, z) - GetGroundHeight(x + 0.3f, z), 0.6f, GetGroundHeight(x, z - 0.3f) - GetGroundHeight(x, z + 0.3f)});
            float light = 1.0f;
            for (const Tree &tree : trees) {
                float along = (x - tree.x) * away.x + (z - tree.z) * away.y;
                float across = std::abs((x - tree.x) * away.y - (z - tree.z) * away.x);
                if (along < 0.0f || along > 60.0f)
                    continue;
                float soft = 0.25f + along * 0.022f;
                float cover = std::clamp((tree.radius * 1.2f + soft - across) / (2.0f * soft), 0.0f, 1.0f);
                light *= 1.0f - cover * 0.85f * std::exp(-along * 0.02f);
            }
            light *= 0.55f + 0.75f * SampleNoise(x * 0.5f + 300.0f, z * 0.28f + 300.0f, 4096);
            float shade = 0.22f + 0.78f * std::min(light, 1.0f);
            float wet = std::clamp((height + 0.1f) / 0.3f, 0.35f, 1.0f);
            mesh.vertices.push_back(MakeVertex(Vector3{x, height, z}, normal, Vector2{x * 0.28f, z * 0.28f}, Vector3{shade, shade, shade} * wet, 0.0f));
        }
    }
    AddGridIndices(mesh, columns, rows, columns > 60);
}

// Adds up to count tufts from z = from over reach, side to each side: along the shore and in patches.
void AddGrass(Mesh &mesh, float from, float reach, float side, int count)
{
    int placed = 0;
    for (int attempt = 0; attempt < 6000 && placed < count; attempt++) {
        float z = from + reach * std::pow(PickRandom(0.0f, 1.0f), 1.5f);
        float x = PickRandom(-side, side);
        float pond = GetPondDistance(x, z);
        bool shore = pond > 1.02f && pond < 1.35f;
        if (pond < 1.02f || (!shore && SampleNoise(x * 0.5f + 70.0f, z * 0.5f + 70.0f, 4096) < 0.5f) || (std::abs(x) < 1.5f && z > -1.0f))
            continue;
        // Low in front of the camera, so that the pond stays in view.
        bool inFront = z > -6.0f && std::abs(x) < 4.6f;
        float size = PickRandom(0.22f, 0.5f) * (inFront ? 0.42f : 1.0f);
        float turn = PickRandom(0.0f, PI);
        float shade = PickRandom(0.45f, 0.9f);
        Vector3 root{x, GetGroundHeight(x, z) + size * 0.9f, z};
        for (int card = 0; card < (z > -11.0f && z < 6.0f ? 2 : 1); card++) {
            Vector3 right{std::cos(turn) * size, 0.0f, std::sin(turn) * size};
            AddCard(mesh, root, right, Vector3{0.0f, size, 0.0f}, Vector3{0.0f, 1.0f, 0.0f}, Vector3{shade, shade, shade}, 0.0f, 0.35f);
            turn += PI / 2.0f;
        }
        if (from + reach > 0.0f || IsEverVisible(root, size * 1.5f))
            placed++;
    }
}

// Ferns and bushes: sprays of leaves low on the ground.
void AddUndergrowth(Forest &forest)
{
    for (int bush = 0; bush < 75; bush++) {
        float x = PickRandom(4.5f, 28.0f) * (PickRandom(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
        float z = PickRandom(-60.0f, -5.0f);
        if (GetPondDistance(x, z) < 1.3f)
            continue;
        Vector3 root{x, GetGroundHeight(x, z) + 0.3f, z};
        for (int spray = 0; spray < 4; spray++) {
            Vector3 center = root + Vector3{PickRandom(-0.9f, 0.9f), PickRandom(0.0f, 0.8f), PickRandom(-0.9f, 0.9f)};
            AddSpray(forest, center, root, PickRandom(0.45f, 0.85f));
        }
    }
}

// A wall of sky far behind the trees: the vertex program gives it the haze's colour in each direction.
void AddSky(Mesh &mesh)
{
    constexpr int COLUMNS = 35;
    constexpr int ROWS = 22;
    constexpr float DISTANCE = 420.0f;
    for (int row = 0; row <= ROWS; row++) {
        for (int column = 0; column <= COLUMNS; column++) {
            float x = (static_cast<float>(column) / COLUMNS * 2.0f - 1.0f) * DISTANCE * 1.15f;
            float y = (static_cast<float>(row) / ROWS * 1.1f - 0.22f) * DISTANCE;
            mesh.vertices.push_back(MakeVertex(Vector3{x, y, -DISTANCE}, Vector3{0.0f, 0.0f, 1.0f}, Vector2{0.5f, 0.5f}, Vector3{0.0f, 0.0f, 0.0f}, 0.0f));
        }
    }
    AddGridIndices(mesh, COLUMNS, ROWS, false);
}

// The same sky in every direction: a dome that flies along with the camera.
void AddSkyAround(Mesh &mesh)
{
    constexpr int COLUMNS = 56;
    constexpr int ROWS = 16;
    constexpr float DISTANCE = 420.0f;
    for (int row = 0; row <= ROWS; row++) {
        float up = -0.35f + (0.5f * PI + 0.35f) * static_cast<float>(row) / ROWS;
        for (int column = 0; column <= COLUMNS; column++) {
            float turn = 2.0f * PI * static_cast<float>(column) / COLUMNS;
            Vector3 direction{std::cos(up) * std::cos(turn), std::sin(up), std::cos(up) * std::sin(turn)};
            mesh.vertices.push_back(MakeVertex(direction * DISTANCE, direction * -1.0f, Vector2{0.5f, 0.5f}, Vector3{0.0f, 0.0f, 0.0f}, 0.0f));
        }
    }
    AddGridIndices(mesh, COLUMNS, ROWS, false);
}

// The pond's surface, a grid fine enough for its texture coordinates to be computed by vertex.
void AddWater(Mesh &mesh)
{
    constexpr int COLUMNS = 24;
    constexpr int ROWS = 32;
    for (int row = 0; row < ROWS; row++) {
        for (int column = 0; column < COLUMNS; column++) {
            constexpr int CORNERS[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (const auto &corner : CORNERS) {
                float x = -10.0f + 20.0f * static_cast<float>(column + corner[0]) / COLUMNS;
                float z = 1.0f - 27.0f * static_cast<float>(row + corner[1]) / ROWS;
                mesh.vertices.push_back(MakeVertex(Vector3{x, 0.0f, z}, Vector3{0.0f, 1.0f, 0.0f}, Vector2{x, z}, Vector3{1.0f, 1.0f, 1.0f}, 0.0f));
            }
        }
    }
}

// Banks of mist, far ones first (they blend). Their colour is their density.
void AddMist(Mesh &mesh)
{
    for (int bank = 0; bank < 9; bank++) {
        float z = -50.0f + 5.2f * static_cast<float>(bank);
        float width = PickRandom(6.0f, 12.0f);
        float height = PickRandom(0.7f, 1.5f);
        float density = PickRandom(0.32f, 0.55f);
        AddCard(mesh, Vector3{PickRandom(-7.0f, 7.0f), height * 0.75f, z}, Vector3{width, 0.0f, 0.0f}, Vector3{0.0f, height, 0.0f}, Vector3{0.0f, 0.0f, 1.0f},
                Vector3{density, density, density}, 1.0f, 1.0f);
    }
}

// Sorts a mesh's quads by distance in steps of a metre, near ones first, so that the depth test hides most of the rest.
void SortQuads(Mesh &mesh)
{
    struct Quad {
        Vertex corners[4];
    };
    auto getDepth = [](const Quad &quad) {
        return std::floor((quad.corners[0].position.z + quad.corners[2].position.z) * 0.5f);
    };
    auto *quads = reinterpret_cast<Quad *>(mesh.vertices.data());
    std::stable_sort(quads, quads + mesh.vertices.size() / 4, [&](const Quad &a, const Quad &b) {
        return getDepth(a) > getDepth(b);
    });
}

}  // namespace

float GetGroundHeight(float x, float z)
{
    float shore = std::clamp((GetPondDistance(x, z) - 0.85f) / 0.55f, 0.0f, 1.0f);
    shore = shore * shore * (3.0f - 2.0f * shore);
    float bumps = SampleNoise(x * 0.22f + 40.0f, z * 0.22f + 200.0f, 4096) * 0.9f + SampleNoise(x * 0.8f + 90.0f, z * 0.8f + 300.0f, 4096) * 0.18f;
    float hills = std::max(std::abs(x) - 9.0f, 0.0f) * 0.07f;
    return std::lerp(-0.7f, 0.12f + bumps * 0.6f + hills, shore);
}

void BuildForest(Forest &forest)
{
    std::vector<Tree> trees = PlaceTrees();
    for (const Tree &tree : trees)
        AddTree(forest, tree);
    AddGround(forest.ground, trees, 98, 82, 18);
    AddGround(forest.coarseGround, {}, 21, 30, 6);
    AddUndergrowth(forest);
    AddGrass(forest.grass, 3.0f, -42.0f, 13.0f, 760);
    AddGrass(forest.grass, 3.0f, 34.0f, 22.0f, 420);
    AddSky(forest.sky);
    AddSkyAround(forest.skyAround);
    AddWater(forest.water);
    AddMist(forest.mist);
    std::printf("gl_god_rays: %u trees, vertices: trunks %u, leaves %u, grass %u, ground %u\n", static_cast<unsigned>(trees.size()),
                static_cast<unsigned>(forest.trunks.indices.size()), static_cast<unsigned>(forest.leaves.vertices.size()),
                static_cast<unsigned>(forest.grass.vertices.size()), static_cast<unsigned>(forest.ground.vertices.size()));
    for (Mesh *mesh : {&forest.leaves, &forest.simpleLeaves, &forest.grass})
        SortQuads(*mesh);
    for (Mesh *mesh : {&forest.ground, &forest.coarseGround, &forest.trunks, &forest.leaves, &forest.simpleLeaves, &forest.grass})
        SplitMesh(*mesh);
    for (Mesh *mesh : {&forest.ground, &forest.coarseGround, &forest.trunks, &forest.leaves, &forest.simpleLeaves, &forest.grass, &forest.sky,
                       &forest.skyAround, &forest.water, &forest.mist}) {
        UploadMesh(*mesh);
    }
}

}  // namespace god_rays
