// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What register combiner stages and textures cost the GPU a pixel: full-screen layers without depth or blending, each
// timed from an idle GPU to glFinish (the fastest of a few frames), less the same frame without layers. First one to
// eight general combiner stages reading no texture to four, trilinear: the first stage reads every texture and the
// others pass its result on, so only the number of stages changes. Then one stage with the textures sampled in other
// ways: bilinear from one mipmap level, enlarged from the largest level, from the smallest levels alone, and with only
// some of them trilinear. The window has 16-bit colour, so that writing the pixels costs little. Only a console gives
// real times: xemu draws on the PC's GPU.
//
// Lines: "gl_fill_cost: RESULT <textures> textures <stages> stages <milliseconds> ms <clocks> clocks a pixel", in clocks
// of the GPU's 233 MHz (the sampling's name in place of the stages where that is what changes), a PASS or FAIL line for
// each number of textures (no GL error), then "gl_fill_cost: done, N passed, M failed".

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr int LAYERS = 32;
constexpr int FRAMES = 5;
constexpr int MOST_STAGES = 8;
constexpr int MOST_TEXTURES = 4;
constexpr int TEXTURE_SIDE = 256;
constexpr double GPU_CLOCKS_PER_MICROSECOND = 233.33;

int passed = 0;
int failed = 0;
GLuint textures[MOST_TEXTURES] = {};

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_fill_cost: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// Four compressed textures of noise with mipmaps, sampled trilinear, as a title's surfaces are.
void MakeTextures()
{
    std::vector<uint32_t> texels(TEXTURE_SIDE * TEXTURE_SIDE);
    uint32_t seed = 12345;
    glGenTextures(MOST_TEXTURES, textures);
    for (int unit = 0; unit < MOST_TEXTURES; unit++) {
        for (uint32_t &texel : texels) {
            seed = seed * 1664525u + 1013904223u;
            texel = (seed >> 8) | 0xFF808080u;
        }
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, TEXTURE_SIDE, TEXTURE_SIDE, 0, GL_BGRA, GL_UNSIGNED_BYTE, texels.data());
    }
}

void SetTextures(int count)
{
    for (int unit = 0; unit < MOST_TEXTURES; unit++) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
        if (unit < count)
            glEnable(GL_TEXTURE_2D);
        else
            glDisable(GL_TEXTURE_2D);
    }
}

// The first stage is texture 0 x texture 1 + texture 2 x texture 3 (the primary colour for a unit that is off) into
// spare 0; each later one is spare 0 x 1. The final combiner puts spare 0 out.
void SetCombiners(int stages, int textureCount)
{
    constexpr GLenum VARIABLES[MOST_TEXTURES] = {GL_VARIABLE_A_NV, GL_VARIABLE_B_NV, GL_VARIABLE_C_NV, GL_VARIABLE_D_NV};
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, stages);
    for (int stage = 0; stage < stages; stage++) {
        GLenum combiner = GL_COMBINER0_NV + static_cast<GLenum>(stage);
        for (GLenum portion : {GL_RGB, GL_ALPHA}) {
            for (int variable = 0; variable < MOST_TEXTURES; variable++) {
                GLenum input = variable == 0 ? GL_SPARE0_NV : GL_ZERO;
                GLenum mapping = variable == 1 ? GL_UNSIGNED_INVERT_NV : GL_UNSIGNED_IDENTITY_NV;
                if (stage == 0) {
                    input = variable < textureCount ? GL_TEXTURE0_ARB + static_cast<GLenum>(variable) : GL_PRIMARY_COLOR_NV;
                    mapping = GL_UNSIGNED_IDENTITY_NV;
                }
                glCombinerInputNV(combiner, portion, VARIABLES[variable], input, mapping, portion);
            }
            glCombinerOutputNV(combiner, portion, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
        }
    }
    for (GLenum variable : {GL_VARIABLE_A_NV, GL_VARIABLE_B_NV, GL_VARIABLE_C_NV})
        glFinalCombinerInputNV(variable, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
    glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
}

// How the textures are sampled: the minifying filter, the lowest mipmap level read, and the texels a pixel steps over.
struct Sampling {
    const char *name;
    GLint filter;
    GLint baseLevel;
    float texelsPerPixel;
};

constexpr Sampling TRILINEAR = {"trilinear", GL_LINEAR_MIPMAP_LINEAR, 0, 1.0f};
constexpr Sampling BILINEAR = {"bilinear", GL_LINEAR_MIPMAP_NEAREST, 0, 1.0f};
constexpr Sampling OTHER_SAMPLINGS[] = {
    {"trilinear between levels", GL_LINEAR_MIPMAP_LINEAR, 0, 1.5f},
    BILINEAR,
    {"bilinear between levels", GL_LINEAR_MIPMAP_NEAREST, 0, 1.4f},
    {"enlarged", GL_LINEAR_MIPMAP_LINEAR, 0, 0.25f},
    {"8 x 8 texels", GL_LINEAR_MIPMAP_LINEAR, 5, 1.0f},
};
float texelsPerPixel = 1.0f;

// Samples the first unitCount units' textures as sampling says.
void SetSampling(const Sampling &sampling, int unitCount = MOST_TEXTURES)
{
    texelsPerPixel = sampling.texelsPerPixel;
    for (int unit = 0; unit < unitCount; unit++) {
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sampling.filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, sampling.baseLevel);
    }
}

// Each unit's texture coordinates are scaled a little apart.
void DrawLayer()
{
    constexpr float CORNERS[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    glColor4f(0.6f, 0.7f, 0.8f, 1.0f);
    glBegin(GL_QUADS);
    for (const auto &corner : CORNERS) {
        for (int unit = 0; unit < MOST_TEXTURES; unit++) {
            float repeats = texelsPerPixel * (1.0f + 0.05f * static_cast<float>(unit));
            glMultiTexCoord2f(GL_TEXTURE0 + static_cast<GLenum>(unit), corner[0] * repeats * WIDTH / TEXTURE_SIDE,
                              corner[1] * repeats * HEIGHT / TEXTURE_SIDE);
        }
        glVertex2f(corner[0] * 2.0f - 1.0f, corner[1] * 2.0f - 1.0f);
    }
    glEnd();
}

// The fastest frame of layers full-screen layers, in microseconds.
double TimeLayers(int layers)
{
    double fastest = 1e30;
    for (int frame = 0; frame < FRAMES; frame++) {
        glClear(GL_COLOR_BUFFER_BIT);
        glFinish();
        Clock::time_point start = Clock::now();
        for (int layer = 0; layer < layers; layer++)
            DrawLayer();
        glFinish();
        double microseconds = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        if (frame > 0)
            fastest = std::min(fastest, microseconds);
        gl::SwapBuffers();
    }
    return fastest;
}

// The layers' time as it is and in the GPU's clocks a pixel, logged after what was drawn.
void MeasureLayers(int textureCount, const char *drawn)
{
    status::SetDetail("%d textures, %s", textureCount, drawn);
    double microseconds = TimeLayers(LAYERS) - TimeLayers(0);
    double clocks = microseconds * GPU_CLOCKS_PER_MICROSECOND / (static_cast<double>(WIDTH) * HEIGHT * LAYERS);
    status::Report(status::Verdict::INFO, "gl_fill_cost: RESULT %d textures %s %.2f ms %.3f clocks a pixel\n", textureCount, drawn, microseconds / 1000.0,
                   clocks);
}

void MeasureTextureCount(int textureCount)
{
    while (glGetError() != GL_NO_ERROR) {
        // Clears errors left behind.
    }
    SetTextures(textureCount);
    for (int stages = 1; stages <= MOST_STAGES; stages++) {
        SetCombiners(stages, textureCount);
        char drawn[16];
        std::snprintf(drawn, sizeof(drawn), "%d stages", stages);
        MeasureLayers(textureCount, drawn);
    }
    if (textureCount > 0) {
        SetCombiners(1, textureCount);
        for (const Sampling &sampling : OTHER_SAMPLINGS) {
            SetSampling(sampling);
            MeasureLayers(textureCount, sampling.name);
        }
        for (int trilinear = 1; trilinear < textureCount; trilinear++) {
            SetSampling(BILINEAR);
            SetSampling(TRILINEAR, trilinear);
            char drawn[32];
            std::snprintf(drawn, sizeof(drawn), "%d of them trilinear", trilinear);
            MeasureLayers(textureCount, drawn);
        }
        SetSampling(TRILINEAR);
    }
    GLenum error = glGetError();
    char check[48];
    std::snprintf(check, sizeof(check), "%d textures draw without an error", textureCount);
    char detail[32];
    std::snprintf(detail, sizeof(detail), "error 0x%04X", error);
    Report(error == GL_NO_ERROR, check, detail);
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 16, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("gl_fill_cost: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    if (!gl::SetSwapInterval(0))
        std::printf("gl_fill_cost: the swap interval stays as it was\n");
    status::Start("gl_fill_cost", MOST_TEXTURES + 1, status::Display::OVER_GPU);
    MakeTextures();
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_REGISTER_COMBINERS_NV);
    for (int textureCount = 0; textureCount <= MOST_TEXTURES; textureCount++) {
        status::Begin("%d textures", textureCount);
        MeasureTextureCount(textureCount);
    }
    std::printf("gl_fill_cost: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;) {
        glClear(GL_COLOR_BUFFER_BIT);
        DrawLayer();
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
