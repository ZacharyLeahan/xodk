// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The vertex programs' text (programs.hpp). The surface program is put together from parts: moved by the wind or not, lit or not.

#include "programs.hpp"

#include <GL/glext.h>
#include <cstdio>
#include <cstring>
#include <string>

namespace god_rays {

namespace {

// The surface's light goes into the primary colour, how much haze lies in front of it into its alpha, and the haze's
// colour in that direction (cool away from the sun, gold and glowing towards it) into the secondary colour.
constexpr const char *PROGRAM_HEAD = R"(!!ARBvp1.0
PARAM mvp[4] = { state.matrix.mvp };
PARAM eye = program.env[0];
PARAM sun = program.env[1];
PARAM cool = program.env[2];
PARAM warm = program.env[3];
PARAM haze = program.env[4];
PARAM wind = program.env[5];
PARAM ambient = program.env[6];
PARAM sunlight = program.env[7];
PARAM glow = program.env[8];
PARAM constants = { 0.0, 1.0, 0.0, 0.0 };
PARAM wave = { 0.13, 0.07, 0.11, 0.0 };
TEMP place, toward, scalars, facing, light, color;
)";

// Leaves and grass move in the wind; trunks and the ground stand still.
constexpr const char *PROGRAM_WIND = R"(DP3 scalars.x, wave, vertex.position;
ADD scalars.x, scalars.x, wind.w;
FRC scalars.x, scalars.x;
SUB scalars.y, constants.y, scalars.x;
MUL scalars.x, scalars.x, scalars.y;
MUL scalars.x, scalars.x, vertex.color.w;
MAD place.xyz, wind, scalars.x, vertex.position;
MOV place.w, constants.y;
)";

constexpr const char *PROGRAM_STILL = "MOV place, vertex.position;\n";

// The position on screen, and the haze in front of it.
constexpr const char *PROGRAM_HAZE = R"(DP4 result.position.x, mvp[0], place;
DP4 result.position.y, mvp[1], place;
DP4 result.position.z, mvp[2], place;
DP4 result.position.w, mvp[3], place;
SUB toward.xyz, place, eye;
DP3 scalars.x, toward, toward;
RSQ scalars.y, scalars.x;
MUL toward.xyz, toward, scalars.y;
MUL scalars.x, scalars.x, scalars.y;
DP3 facing.x, toward, sun;
MAX facing.x, facing.x, constants.x;
MUL facing.y, facing.x, facing.x;
MUL facing.y, facing.y, facing.y;
MUL facing.z, facing.y, facing.y;
MUL facing.w, facing.z, facing.z;
MUL facing.w, facing.w, facing.w;
MUL facing.w, facing.w, facing.w;
MUL scalars.z, place.y, haze.z;
SUB scalars.z, constants.y, scalars.z;
MAX scalars.z, scalars.z, constants.x;
MAD scalars.z, scalars.z, haze.y, haze.x;
MUL scalars.x, scalars.x, scalars.z;
EX2 scalars.x, -scalars.x;
SUB result.color.primary.w, constants.y, scalars.x;
SUB color.xyz, warm, cool;
MAD color.xyz, color, facing.y, cool;
MAD result.color.secondary.xyz, glow, facing.w, color;
MOV result.texcoord[0], vertex.texcoord;
)";

// The surface's own light: not needed for the rays' source, which shows what hides the sky.
constexpr const char *PROGRAM_LIGHT = R"(DP3 light.x, vertex.normal, sun;
MAX light.x, light.x, constants.x;
MAD light.x, facing.z, ambient.w, light.x;
MAD light.xyz, sunlight, light.x, ambient;
MUL result.color.primary.xyz, light, vertex.color;
)";

// The pond: unit 0 the ripples, unit 1 the reflection at the vertex's place on screen, the primary alpha how much the
// water reflects (more at a low angle).
constexpr const char *WATER_PROGRAM = R"(!!ARBvp1.0
PARAM mvp[4] = { state.matrix.mvp };
PARAM eye = program.env[0];
PARAM ripple = program.env[9];
PARAM mirror[4] = { program.env[10..13] };
PARAM constants = { 0.5, 1.0, 0.0, 0.45 };
TEMP clip, view, scalars;
DP4 clip.x, mvp[0], vertex.position;
DP4 clip.y, mvp[1], vertex.position;
DP4 clip.z, mvp[2], vertex.position;
DP4 clip.w, mvp[3], vertex.position;
MOV result.position, clip;
MAD result.texcoord[0].xy, vertex.position.xzzz, ripple.z, ripple;
MOV result.texcoord[0].zw, constants.zzzy;
DP4 clip.x, mirror[0], vertex.position;
DP4 clip.y, mirror[1], vertex.position;
DP4 clip.w, mirror[3], vertex.position;
RCP scalars.w, clip.w;
MUL scalars.xy, clip, scalars.w;
MAD result.texcoord[1].xy, scalars, constants.x, constants.x;
MOV result.texcoord[1].zw, constants.zzzy;
SUB view, eye, vertex.position;
DP3 scalars.x, view, view;
RSQ scalars.x, scalars.x;
MAD scalars.y, -view.y, scalars.x, constants.y;
MUL scalars.y, scalars.y, scalars.y;
MAD result.color.primary.w, scalars.y, constants.w, constants.x;
MOV result.color.primary.xyz, constants.y;
END
)";

// Compiles text into a new program; false, and the GL's message in the debug output, when it has a mistake.
bool CompileProgram(GLuint &program, const char *text)
{
    glGenProgramsARB(1, &program);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, program);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, static_cast<GLsizei>(std::strlen(text)), text);
    if (glGetError() == GL_NO_ERROR)
        return true;
    std::printf("gl_god_rays: vertex program: %s\n", reinterpret_cast<const char *>(glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    return false;
}

}  // namespace

bool CreatePrograms(Programs &programs)
{
    bool compiled = CompileProgram(programs.water, WATER_PROGRAM);
    for (int moving = 0; moving < 2; moving++) {
        for (int lit = 0; lit < 2; lit++) {
            std::string text = PROGRAM_HEAD;
            text += moving != 0 ? PROGRAM_WIND : PROGRAM_STILL;
            text += PROGRAM_HAZE;
            text += lit != 0 ? PROGRAM_LIGHT : "";
            text += "END\n";
            compiled = CompileProgram(programs.surface[moving][lit], text.c_str()) && compiled;
        }
    }
    return compiled;
}

void SetProgramParameter(GLuint index, float x, float y, float z, float w)
{
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, index, x, y, z, w);
}

}  // namespace god_rays
