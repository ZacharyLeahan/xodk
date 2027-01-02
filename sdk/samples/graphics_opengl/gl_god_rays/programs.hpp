// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The vertex programs (ARB_vertex_program) and their environment parameters.

#pragma once

#include <GL/gl.h>

namespace god_rays {

// The environment parameters' indices, as the programs' text names them.
constexpr GLuint EYE_PARAMETER = 0;
constexpr GLuint SUN_PARAMETER = 1;
constexpr GLuint COOL_HAZE_PARAMETER = 2;      // the haze's colour away from the sun
constexpr GLuint WARM_HAZE_PARAMETER = 3;      // and towards it
constexpr GLuint HAZE_DENSITY_PARAMETER = 4;   // everywhere, added at the ground, and how fast that ends with height
constexpr GLuint WIND_PARAMETER = 5;           // its direction, and its phase in w
constexpr GLuint AMBIENT_PARAMETER = 6;        // the ambient light, and in w how much of the sun shines through
constexpr GLuint SUNLIGHT_PARAMETER = 7;
constexpr GLuint GLOW_PARAMETER = 8;           // the light around the sun
constexpr GLuint RIPPLE_PARAMETER = 9;         // the ripples' offset, and their scale in z
constexpr GLuint MIRROR_PARAMETER = 10;        // 10 to 13: the matrix of the camera that drew the reflection

struct Programs {
    GLuint surface[2][2] = {};  // [moved by the wind][lit]
    GLuint water = 0;
};

// Compiles the programs; false, and the GL's message in the debug output, when one does not compile.
[[nodiscard]] bool CreatePrograms(Programs &programs);

void SetProgramParameter(GLuint index, float x, float y, float z, float w);

}  // namespace god_rays
