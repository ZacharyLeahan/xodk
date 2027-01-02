// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Drawing the frame (scene.hpp).

#include "scene.hpp"

#include "combiners.hpp"
#include "mesh.hpp"

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace god_rays {

using xodk::math::Matrix4;
using xodk::math::Vector2;
using xodk::math::Vector3;
using xodk::math::Vector4;

namespace {

namespace gl = xodk::graphics::gl;

// --- The surfaces' light and material

void SetFrameParameters(float seconds)
{
    Vector3 sun = GetSunDirection();
    SetProgramParameter(SUN_PARAMETER, sun.x, sun.y, sun.z, 0.0f);
    SetProgramParameter(COOL_HAZE_PARAMETER, 0.30f, 0.38f, 0.42f, 0.0f);
    SetProgramParameter(WARM_HAZE_PARAMETER, 0.86f, 0.60f, 0.34f, 0.0f);
    SetProgramParameter(HAZE_DENSITY_PARAMETER, 0.020f, 0.030f, 0.16f, 0.0f);
    SetProgramParameter(WIND_PARAMETER, 0.34f, 0.10f, 0.22f, seconds * 0.22f);
    SetProgramParameter(SUNLIGHT_PARAMETER, 1.0f, 0.74f, 0.42f, 0.0f);
    SetProgramParameter(GLOW_PARAMETER, 0.34f, 0.27f, 0.16f, 0.0f);
}

// Sets how much of the sun shines through what is drawn next (leaves and grass against the light).
void SetTranslucency(float translucency)
{
    SetProgramParameter(AMBIENT_PARAMETER, 0.15f, 0.18f, 0.20f, translucency);
}

// The lit texture behind its haze.
void SetSurfaceCombiners()
{
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
    SetCombinerSum(0, GL_RGB, {TEXTURE, PRIMARY, ZERO, ZERO}, GL_SPARE0_NV, GL_SCALE_BY_TWO_NV);
    DisableCombinerPortion(0, GL_ALPHA);
    SetFinalCombiner({PRIMARY_ALPHA, SECONDARY, SPARE0, ZERO}, TEXTURE_ALPHA);
    glEnable(GL_REGISTER_COMBINERS_NV);
}

// --- The forest

// What a drawing of the forest is for. The window has the detailed meshes; the two small pictures have simpler ones.
enum class View : uint8_t { WINDOW, REFLECTION, RAY_SOURCE };

// In free flight, leaves beyond this distance are drawn with one card a spray.
constexpr float DETAILED_LEAVES_DISTANCE = 7.0f;

// Adds the sun's disc to the sky behind the trees.
void DrawSun(const Scene &scene, Vector3 eye)
{
    constexpr float SIZES[2] = {24.0f, 70.0f};
    constexpr float COLORS[2][3] = {{1.0f, 0.95f, 0.80f}, {0.40f, 0.25f, 0.10f}};
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glBindTexture(GL_TEXTURE_2D, scene.textures.glow);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthMask(GL_FALSE);
    Vector3 center = eye + GetSunDirection() * 380.0f;
    glBegin(GL_QUADS);
    for (int layer = 0; layer < 2; layer++) {
        glColor3fv(COLORS[layer]);
        for (const auto &corner : QUAD_CORNERS) {
            glTexCoord2fv(corner);
            glVertex3f(center.x + (corner[0] * 2.0f - 1.0f) * SIZES[layer], center.y + (corner[1] * 2.0f - 1.0f) * SIZES[layer], center.z);
        }
    }
    glEnd();
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glEnable(GL_REGISTER_COMBINERS_NV);
}

// Draws leaves or grass: cards whose empty texels the alpha test drops.
void DrawCards(const Mesh &mesh, GLuint texture, float translucency, const Camera &camera, bool mirrored, const DistanceRange &range)
{
    SetTranslucency(translucency);
    glBindTexture(GL_TEXTURE_2D, texture);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.45f);
    DrawMeshInView(mesh, camera, mirrored, range);
    glDisable(GL_ALPHA_TEST);
}

// Draws the sky last, where nothing hides it. In free flight a dome moves along with the camera.
void DrawSky(const Scene &scene, const Camera &camera, float eyeHeight)
{
    glBindTexture(GL_TEXTURE_2D, scene.textures.ground);
    if (!camera.free) {
        DrawMesh(scene.forest.sky);
        return;
    }
    glPushMatrix();
    glTranslatef(camera.eye.x, 0.0f, camera.eye.z);
    SetProgramParameter(EYE_PARAMETER, 0.0f, eyeHeight, 0.0f, 1.0f);
    DrawMesh(scene.forest.skyAround);
    SetProgramParameter(EYE_PARAMETER, camera.eye.x, eyeHeight, camera.eye.z, 1.0f);
    glPopMatrix();
}

void DrawLeaves(const Scene &scene, const Camera &camera, View view, float farthest)
{
    constexpr float TRANSLUCENCY = 1.1f;
    bool mirrored = view == View::REFLECTION;
    bool window = view == View::WINDOW;
    if (window) {
        DistanceRange range{.farthest = camera.free ? DETAILED_LEAVES_DISTANCE : farthest};
        DrawCards(scene.forest.leaves, scene.textures.leaves, TRANSLUCENCY, camera, mirrored, range);
    }
    if (!window || camera.free) {
        DistanceRange range{.farthest = farthest};
        if (window)
            range.nearest = DETAILED_LEAVES_DISTANCE;
        DrawCards(scene.forest.simpleLeaves, scene.textures.leaves, TRANSLUCENCY, camera, mirrored, range);
    }
}

// Draws the forest with the combiners already set. Beyond farthest the haze has closed, so free flight draws nothing there.
void DrawForest(const Scene &scene, const Camera &camera, View view)
{
    bool mirrored = view == View::REFLECTION;
    bool window = view == View::WINDOW;
    float farthest = window ? 60.0f : mirrored ? 34.0f : 50.0f;
    int lit = view == View::RAY_SOURCE ? 0 : 1;
    float eyeHeight = mirrored ? -camera.eye.y : camera.eye.y;
    LoadCamera(camera);
    if (mirrored)
        glScalef(1.0f, -1.0f, 1.0f);
    SetProgramParameter(EYE_PARAMETER, camera.eye.x, eyeHeight, camera.eye.z, 1.0f);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, scene.programs.surface[0][lit]);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glEnable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_TEXTURE_2D);

    SetTranslucency(0.0f);
    glBindTexture(GL_TEXTURE_2D, scene.textures.bark);
    glFrontFace(mirrored ? GL_CW : GL_CCW);
    glEnable(GL_CULL_FACE);
    DrawMeshInView(scene.forest.trunks, camera, mirrored, {.farthest = farthest});
    glDisable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    if (window)
        gl::BeginPass(scene.statistics, "ground");
    if (!mirrored) {
        glBindTexture(GL_TEXTURE_2D, scene.textures.ground);
        DrawMeshInView(window ? scene.forest.ground : scene.forest.coarseGround, camera, mirrored, {.farthest = 90.0f});
    }

    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, scene.programs.surface[1][lit]);
    if (window) {
        gl::BeginPass(scene.statistics, "grass");
        DrawCards(scene.forest.grass, scene.textures.grass, 0.9f, camera, mirrored, {.farthest = 15.0f});
        gl::BeginPass(scene.statistics, "leaves");
    }
    DrawLeaves(scene, camera, view, farthest);

    if (window)
        gl::BeginPass(scene.statistics, "sky");
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, scene.programs.surface[0][lit]);
    DrawSky(scene, camera, eyeHeight);
    DrawSun(scene, Vector3{camera.eye.x, eyeHeight, camera.eye.z});
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_REGISTER_COMBINERS_NV);
}

// --- The water, the mist and the pollen

// Sets the matrix that finds a point of the water in the reflection: the view of the camera that drew it, a frame ago at most.
void SetMirrorParameters(const Camera &camera)
{
    auto setRow = [&](GLuint row, float Vector4::*part, float scale) {
        const Matrix4 &view = camera.view;
        SetProgramParameter(MIRROR_PARAMETER + row, view.columns[0].*part * scale, view.columns[1].*part * scale, view.columns[2].*part * scale,
                            view.columns[3].*part * scale);
    };
    setRow(0, &Vector4::x, 1.0f / HALF_WIDTH);
    setRow(1, &Vector4::y, 1.0f / HALF_HEIGHT);
    setRow(2, &Vector4::z, 1.0f);
    setRow(3, &Vector4::z, -1.0f);
}

// Draws the pond: a texture shader reads the reflection on unit 1, moved by the ripples on unit 0.
void DrawWater(const Scene &scene, const Camera &camera, float seconds)
{
    const GLenum operations[4] = {GL_TEXTURE_2D, GL_OFFSET_TEXTURE_2D_NV, GL_NONE, GL_NONE};
    const GLuint textures[2] = {scene.textures.ripples, scene.reflection.texture};
    const GLfloat offsetMatrix[4] = {0.014f, 0.0f, 0.0f, 0.032f};
    const GLfloat deepWater[4] = {0.030f, 0.045f, 0.035f, 1.0f};
    for (int unit = 0; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        if (unit < 2) {
            glBindTexture(GL_TEXTURE_2D, textures[unit]);
            glEnable(GL_TEXTURE_2D);
        }
        glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, operations[unit]);
    }
    glActiveTexture(GL_TEXTURE1);
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_PREVIOUS_TEXTURE_INPUT_NV, GL_TEXTURE0_ARB);
    glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, offsetMatrix);
    glEnable(GL_TEXTURE_SHADER_NV);

    glCombinerParameterfvNV(GL_CONSTANT_COLOR0_NV, deepWater);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
    SetCombinerSum(0, GL_RGB, {CombinerInput{GL_TEXTURE1_ARB}, ONE, ZERO, ZERO}, GL_SPARE0_NV, GL_NONE);
    DisableCombinerPortion(0, GL_ALPHA);
    SetFinalCombiner({PRIMARY_ALPHA, SPARE0, CONSTANT0, ZERO}, ONE);
    glEnable(GL_REGISTER_COMBINERS_NV);

    SetProgramParameter(EYE_PARAMETER, camera.eye.x, camera.eye.y, camera.eye.z, 1.0f);
    SetProgramParameter(RIPPLE_PARAMETER, seconds * 0.010f, seconds * 0.016f, 0.11f, 0.0f);
    SetMirrorParameters(scene.reflectionCamera);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, scene.programs.water);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    LoadCamera(camera);
    DrawMesh(scene.forest.water);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glDisable(GL_TEXTURE_SHADER_NV);
    glDisable(GL_TEXTURE_2D);
    glActiveTexture(GL_TEXTURE0);
}

// Blends the mist over the pond, in the haze's colour; its alpha is the texture's times the bank's density.
void DrawMist(const Scene &scene, const Camera &camera)
{
    LoadCamera(camera);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, scene.programs.surface[1][1]);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    // White light makes the primary colour the bank's density.
    SetProgramParameter(AMBIENT_PARAMETER, 1.0f, 1.0f, 1.0f, 0.0f);
    SetProgramParameter(SUNLIGHT_PARAMETER, 0.0f, 0.0f, 0.0f, 0.0f);
    glBindTexture(GL_TEXTURE_2D, scene.textures.mist);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
    DisableCombinerPortion(0, GL_RGB);
    SetCombinerSum(0, GL_ALPHA, {TEXTURE_ALPHA, CombinerInput{GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_BLUE}, ZERO, ZERO}, GL_SPARE0_NV, GL_NONE);
    SetFinalCombiner({ZERO, ZERO, ZERO, SECONDARY}, SPARE0);
    glEnable(GL_REGISTER_COMBINERS_NV);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    DrawMesh(scene.forest.mist);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glDisable(GL_VERTEX_PROGRAM_ARB);
}

// Where a pollen mote drifts. In free flight the motes stay in a box around the camera.
Vector3 GetMotePosition(float seed, const Camera &camera, float seconds)
{
    Vector3 place{std::fmod(seed * 3.77f + seconds * 0.12f, 12.0f) - 6.0f + 0.3f * std::sin(seconds * 0.7f + seed),
                  0.3f + std::fmod(seed * 1.91f + seconds * 0.05f, 4.5f) + 0.15f * std::sin(seconds * 1.1f + seed * 2.0f),
                  -1.0f - std::fmod(seed * 5.13f, 17.0f)};
    if (camera.free) {
        place.x = camera.eye.x + std::remainder(place.x - camera.eye.x, 14.0f);
        place.y += std::max(camera.eye.y - 2.2f, 0.0f);
        place.z = camera.eye.z + std::remainder(place.z * 1.7f - camera.eye.z, 24.0f);
    }
    return place;
}

// Adds the pollen: small glows that drift, brighter towards the sun.
void DrawPollen(Scene &scene, const Camera &camera, float seconds)
{
    constexpr int MOTES = 260;
    constexpr size_t COUNT = MOTES * 4;
    StreamVertex *vertex = MapVertices(scene.stream, COUNT);
    if (vertex == nullptr)
        return;
    const auto &columns = camera.view.columns;
    Vector3 right{columns[0].x, columns[1].x, columns[2].x};
    Vector3 up{columns[0].y, columns[1].y, columns[2].y};
    Vector3 sun = GetSunDirection();
    for (int mote = 0; mote < MOTES; mote++) {
        float seed = static_cast<float>(mote);
        Vector3 place = GetMotePosition(seed, camera, seconds);
        float facing = std::max(xodk::math::Dot(xodk::math::Normalize(place - camera.eye), sun), 0.0f);
        float facingCubed = facing * facing * facing;
        float light = 255.0f * facingCubed * facingCubed * (0.55f + 0.45f * std::sin(seconds * 1.7f + seed * 4.1f));
        float size = 0.014f + 0.012f * std::fmod(seed * 0.37f, 1.0f);
        auto red = static_cast<uint8_t>(light);
        auto green = static_cast<uint8_t>(light * 0.80f);
        auto blue = static_cast<uint8_t>(light * 0.48f);
        for (const auto &corner : QUAD_CORNERS) {
            Vector3 position = place + right * ((corner[0] * 2.0f - 1.0f) * size) + up * ((corner[1] * 2.0f - 1.0f) * size);
            *vertex++ = StreamVertex{position, Vector2{corner[0], corner[1]}, {red, green, blue, 255}};
        }
    }
    glBindTexture(GL_TEXTURE_2D, scene.textures.glow);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthMask(GL_FALSE);
    DrawStreamQuads(scene.stream, COUNT);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

}  // namespace

// --- The frame

bool CreateScene(Scene &scene, gl::FrameStatistics *statistics)
{
    constexpr int REFLECTION_WIDTH = 512;
    constexpr int REFLECTION_HEIGHT = 256;
    scene.statistics = statistics;
    scene.textures = MakeTextures();
    BuildForest(scene.forest);
    if (!CreatePrograms(scene.programs))
        return false;
    if (!CreateGodRays(scene.rays) || !CreateTarget(scene.reflection, REFLECTION_WIDTH, REFLECTION_HEIGHT, true)) {
        std::printf("gl_god_rays: a framebuffer object is incomplete\n");
        return false;
    }
    if (!CreateVertexStream(scene.stream)) {
        std::printf("gl_god_rays: no memory for the vertex stream\n");
        return false;
    }
    return true;
}

void DrawScene(Scene &scene, const Camera &camera, const RayOptions &options, float seconds)
{
    // The rays fade with the sun to the side; behind the camera there are none.
    float facing = std::clamp((xodk::math::TransformPoint(camera.view, camera.eye + GetSunDirection()).z + 0.15f) / -0.45f, 0.0f, 1.0f);
    Vector2 sun = facing > 0.0f ? ProjectSun(camera) : Vector2{0.5f, 0.5f};
    bool pondInView = !camera.free || IsInView(camera, POND_CENTER, POND_RADIUS);
    // The rays and the reflection take turns, a frame each (both in the first two), and neither is drawn while it is out of view.
    bool first = scene.frame < 2;
    bool drawsRays = (first || scene.frame % 2 == 0) && facing > 0.0f && (options.strength > 0.0f || options.showSource);
    bool drawsReflection = (first || scene.frame % 2 == 1) && pondInView;
    scene.frame++;
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    SetFrameParameters(seconds);
    if (drawsRays) {
        gl::BeginPass(scene.statistics, "ray source");
        BeginRaySource(scene.rays);
        DrawForest(scene, camera, View::RAY_SOURCE);
        gl::BeginPass(scene.statistics, "rays");
        GatherRays(scene.rays, sun);
    }
    if (drawsReflection) {
        gl::BeginPass(scene.statistics, "reflection");
        scene.reflectionCamera = camera;
        BeginTarget(scene.reflection);
        ClearTarget();
        SetSurfaceCombiners();
        DrawForest(scene, camera, View::REFLECTION);
    }

    gl::BeginPass(scene.statistics, "trunks");
    BeginWindow();
    ClearTarget();
    SetSurfaceCombiners();
    DrawForest(scene, camera, View::WINDOW);
    gl::BeginPass(scene.statistics, "water");
    if (pondInView)
        DrawWater(scene, camera, seconds);
    gl::BeginPass(scene.statistics, "mist");
    glEnable(GL_TEXTURE_2D);
    DrawMist(scene, camera);
    DrawPollen(scene, camera, seconds);

    gl::BeginPass(scene.statistics, "composite");
    if (options.showSource)
        ShowRaySource(scene.rays);
    else
        CompositeRays(scene.rays, scene.stream, options.strength * facing, sun);
    gl::EndPass(scene.statistics);
    glDisable(GL_TEXTURE_2D);
}

}  // namespace god_rays
