// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Short forms of NV_register_combiners' calls: one portion computes output = scale x (a x b + c x d).

#pragma once

#include <GL/gl.h>
#include <GL/glext.h>
#include <array>

namespace god_rays {

struct CombinerInput {
    GLenum source;
    GLenum mapping = GL_UNSIGNED_IDENTITY_NV;
    GLenum usage = GL_RGB;
};

constexpr CombinerInput ZERO{GL_ZERO};
constexpr CombinerInput ONE{GL_ZERO, GL_UNSIGNED_INVERT_NV};
constexpr CombinerInput TEXTURE{GL_TEXTURE0_ARB};
constexpr CombinerInput TEXTURE_ALPHA{GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA};
constexpr CombinerInput PRIMARY{GL_PRIMARY_COLOR_NV};
constexpr CombinerInput PRIMARY_ALPHA{GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA};
constexpr CombinerInput SECONDARY{GL_SECONDARY_COLOR_NV};
constexpr CombinerInput SPARE0{GL_SPARE0_NV};
constexpr CombinerInput SPARE1{GL_SPARE1_NV};
constexpr CombinerInput CONSTANT0{GL_CONSTANT_COLOR0_NV};
constexpr CombinerInput CONSTANT0_ALPHA{GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA};
constexpr CombinerInput CONSTANT1{GL_CONSTANT_COLOR1_NV};
constexpr CombinerInput CONSTANT1_ALPHA{GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA};

// Sets a stage's RGB or alpha portion to write output.
void SetCombinerSum(int stage, GLenum portion, const std::array<CombinerInput, 4> &inputs, GLenum output, GLenum scale);

// Makes a stage's portion write nothing.
void DisableCombinerPortion(int stage, GLenum portion);

// Sets the final combiner: colour = a x b + (1 - a) x c + d, and the alpha.
void SetFinalCombiner(const std::array<CombinerInput, 4> &inputs, CombinerInput alpha);

}  // namespace god_rays
