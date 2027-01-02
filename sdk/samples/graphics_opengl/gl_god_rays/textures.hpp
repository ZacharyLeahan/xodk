// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The textures, computed at start-up: bark, ground, leaves and grass (DXT1 and DXT5), a glow, a bank of mist and the
// pond's ripples (signed offsets for the texture shader).

#pragma once

#include <GL/gl.h>

namespace god_rays {

struct Textures {
    GLuint bark = 0;
    GLuint ground = 0;
    GLuint leaves = 0;
    GLuint grass = 0;
    GLuint glow = 0;
    GLuint mist = 0;
    GLuint ripples = 0;
};

// Makes every texture in the current GL context.
[[nodiscard]] Textures MakeTextures();

}  // namespace god_rays
