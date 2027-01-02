// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The rays' passes (rays.hpp), in NV_register_combiners.

#include "rays.hpp"

#include "camera.hpp"
#include "combiners.hpp"

#include <GL/gl.h>
#include <GL/glext.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace god_rays {

using xodk::math::Vector2;
using xodk::math::Vector3;

namespace {

constexpr int RAYS_WIDTH = WIDTH / 4;
constexpr int RAYS_HEIGHT = HEIGHT / 4;
constexpr float RAY_LENGTH = 0.88f;  // of the way to the sun
constexpr float RAY_DECAY = 0.982f;  // a sample's weight to the one before it

// The rays' source: the haze's light where little stands in front of it, above a threshold.
void SetSourceCombiners()
{
    const GLfloat threshold[4] = {0.58f, 0.52f, 0.40f, 0.0f};
    glCombinerParameterfvNV(GL_CONSTANT_COLOR0_NV, threshold);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 3);
    SetCombinerSum(0, GL_RGB, {SECONDARY, PRIMARY_ALPHA, ZERO, ZERO}, GL_SPARE0_NV, GL_NONE);
    SetCombinerSum(1, GL_RGB, {SPARE0, PRIMARY_ALPHA, ZERO, ZERO}, GL_SPARE0_NV, GL_NONE);
    SetCombinerSum(2, GL_RGB, {SPARE0, ONE, CombinerInput{GL_CONSTANT_COLOR0_NV, GL_SIGNED_NEGATE_NV}, ONE}, GL_SPARE0_NV, GL_SCALE_BY_TWO_NV);
    for (int stage = 0; stage < 3; stage++)
        DisableCombinerPortion(stage, GL_ALPHA);
    SetFinalCombiner({ZERO, ZERO, ZERO, SPARE0}, TEXTURE_ALPHA);
    glEnable(GL_REGISTER_COMBINERS_NV);
}
// Sets matrices that map (0, 0) to (1, 1) to the whole target.
void SetFlatMatrices()
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, 1.0, 0.0, 1.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
}

// Weighs the four texture units by decay and sums them.
void SetSmearCombiners(float decay)
{
    float sum = 1.0f + decay + decay * decay + decay * decay * decay;
    const std::array<float, 4> weights = {1.0f / sum, decay / sum, decay * decay / sum, decay * decay * decay / sum};
    const GLfloat first[4] = {weights[0], weights[0], weights[0], weights[1]};
    const GLfloat second[4] = {weights[2], weights[2], weights[2], weights[3]};
    glCombinerParameterfvNV(GL_CONSTANT_COLOR0_NV, first);
    glCombinerParameterfvNV(GL_CONSTANT_COLOR1_NV, second);
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    SetCombinerSum(0, GL_RGB, {CombinerInput{GL_TEXTURE0_ARB}, CONSTANT0, CombinerInput{GL_TEXTURE1_ARB}, CONSTANT0_ALPHA}, GL_SPARE0_NV, GL_NONE);
    SetCombinerSum(1, GL_RGB, {CombinerInput{GL_TEXTURE2_ARB}, CONSTANT1, CombinerInput{GL_TEXTURE3_ARB}, CONSTANT1_ALPHA}, GL_SPARE1_NV, GL_NONE);
    DisableCombinerPortion(0, GL_ALPHA);
    DisableCombinerPortion(1, GL_ALPHA);
    SetFinalCombiner({ONE, SPARE0, ZERO, SPARE1}, ONE);
    glEnable(GL_REGISTER_COMBINERS_NV);
}

// Smears from into to, away from the sun: samples 0, 1, 2 and 3 steps (of the way to the sun) from each pixel.
void SmearRays(const Target &from, const Target &to, Vector2 sun, float step, float decay)
{
    BeginTarget(to);
    SetFlatMatrices();
    SetSmearCombiners(decay);
    for (int unit = 0; unit < 4; unit++) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glBindTexture(GL_TEXTURE_2D, from.texture);
        glEnable(GL_TEXTURE_2D);
    }
    glBegin(GL_QUADS);
    for (const auto &corner : QUAD_CORNERS) {
        for (int unit = 0; unit < 4; unit++) {
            float shift = step * static_cast<float>(unit);
            glMultiTexCoord2f(static_cast<GLenum>(GL_TEXTURE0 + unit), std::lerp(corner[0], sun.x, shift), std::lerp(corner[1], sun.y, shift));
        }
        glVertex2fv(corner);
    }
    glEnd();
    for (int unit = 3; unit >= 0; unit--) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        glDisable(GL_TEXTURE_2D);
    }
    glDisable(GL_REGISTER_COMBINERS_NV);
}

}  // namespace

bool CreateGodRays(GodRays &rays)
{
    return CreateTarget(rays.source, RAYS_WIDTH, RAYS_HEIGHT, true) && CreateTarget(rays.gathered, RAYS_WIDTH, RAYS_HEIGHT, false) &&
           CreateTarget(rays.smeared, RAYS_WIDTH, RAYS_HEIGHT, false);
}

void BeginRaySource(const GodRays &rays)
{
    BeginTarget(rays.source);
    ClearTarget();
    SetSourceCombiners();
}

void GatherRays(GodRays &rays, Vector2 sun)
{
    rays.sun = sun;
    SmearRays(rays.source, rays.gathered, sun, RAY_LENGTH / 64.0f, RAY_DECAY);
    SmearRays(rays.gathered, rays.smeared, sun, RAY_LENGTH / 16.0f, std::pow(RAY_DECAY, 4.0f));
    SmearRays(rays.smeared, rays.gathered, sun, RAY_LENGTH / 4.0f, std::pow(RAY_DECAY, 16.0f));
}

void CompositeRays(const GodRays &rays, VertexStream &stream, float strength, Vector2 sun)
{
    constexpr int CELLS = 10;  // a grid, for the darkening towards the corners
    BeginWindow();
    SetFlatMatrices();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, rays.gathered.texture);
    glEnable(GL_TEXTURE_2D);
    // The colour: twice the rays by strength. The alpha, which scales the window: less where the rays are bright, and by the corners' darkening.
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 2);
    SetCombinerSum(0, GL_RGB, {TEXTURE, PRIMARY, ZERO, ZERO}, GL_SPARE0_NV, GL_SCALE_BY_TWO_NV);
    DisableCombinerPortion(0, GL_ALPHA);
    DisableCombinerPortion(1, GL_RGB);
    SetCombinerSum(1, GL_ALPHA, {CombinerInput{GL_SPARE0_NV, GL_UNSIGNED_INVERT_NV, GL_BLUE}, PRIMARY_ALPHA, ZERO, ZERO}, GL_SPARE0_NV, GL_NONE);
    SetFinalCombiner({ZERO, ZERO, ZERO, SPARE0}, SPARE0);
    glEnable(GL_REGISTER_COMBINERS_NV);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_SRC_ALPHA);

    constexpr size_t COUNT = CELLS * CELLS * 4;
    StreamVertex *vertex = MapVertices(stream, COUNT);
    if (vertex != nullptr) {
        auto brightness = static_cast<uint8_t>(strength * 255.0f);
        for (int cell = 0; cell < CELLS * CELLS; cell++) {
            for (const auto &corner : QUAD_CORNERS) {
                float x = (static_cast<float>(cell % CELLS) + corner[0]) / CELLS;
                float y = (static_cast<float>(cell / CELLS) + corner[1]) / CELLS;
                float away = (x - 0.5f) * (x - 0.5f) + (y - 0.5f) * (y - 0.5f);
                auto kept = static_cast<uint8_t>((1.0f - 0.95f * away) * 255.0f);
                Vector2 texture{x - (sun.x - rays.sun.x), y - (sun.y - rays.sun.y)};
                *vertex++ = StreamVertex{Vector3{x, y, 0.0f}, texture, {brightness, brightness, brightness, kept}};
            }
        }
        DrawStreamQuads(stream, COUNT);
    }
    glDisable(GL_BLEND);
    glDisable(GL_REGISTER_COMBINERS_NV);
}

void ShowRaySource(const GodRays &rays)
{
    BeginWindow();
    SetFlatMatrices();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, rays.source.texture);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBegin(GL_QUADS);
    for (const auto &corner : QUAD_CORNERS) {
        glTexCoord2fv(corner);
        glVertex2fv(corner);
    }
    glEnd();
}

}  // namespace god_rays
