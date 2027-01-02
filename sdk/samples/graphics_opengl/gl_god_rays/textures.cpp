// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The textures (textures.hpp), made of noise and drawn shapes.

#include "textures.hpp"

#include "noise.hpp"

#include <GL/glext.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace god_rays {

namespace {

constexpr float PI = std::numbers::pi_v<float>;

// A picture in BGRA, rows from the bottom up.
struct Picture {
    int width;
    int height;
    std::vector<uint8_t> texels;

    Picture(int pictureWidth, int pictureHeight) : width(pictureWidth), height(pictureHeight), texels(static_cast<size_t>(pictureWidth * pictureHeight * 4))
    {
    }

    uint8_t *GetTexel(int x, int y)
    {
        return &texels[static_cast<size_t>((y * width + x) * 4)];
    }

    void SetTexel(int x, int y, float red, float green, float blue, float alpha)
    {
        const float channels[4] = {blue, green, red, alpha};
        for (int channel = 0; channel < 4; channel++)
            GetTexel(x, y)[channel] = static_cast<uint8_t>(std::clamp(channels[channel], 0.0f, 1.0f) * 255.0f);
    }
};

// Uploads picture with its mipmaps. alphaGain raises each level's alpha, so cut-out leaves do not thin out far away.
GLuint UploadTexture(Picture picture, bool repeat, float alphaGain, GLint format = GL_RGBA8)
{
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    for (int level = 0;; level++) {
        glTexImage2D(GL_TEXTURE_2D, level, format, picture.width, picture.height, 0, GL_BGRA, GL_UNSIGNED_BYTE, picture.texels.data());
        if (picture.width == 1 && picture.height == 1)
            return texture;
        Picture half(std::max(picture.width / 2, 1), std::max(picture.height / 2, 1));
        for (int y = 0; y < half.height; y++) {
            for (int x = 0; x < half.width; x++) {
                int right = std::min(x * 2 + 1, picture.width - 1);
                int above = std::min(y * 2 + 1, picture.height - 1);
                int left = std::min(x * 2, picture.width - 1);
                int below = std::min(y * 2, picture.height - 1);
                for (int channel = 0; channel < 4; channel++) {
                    int sum = picture.GetTexel(left, below)[channel] + picture.GetTexel(right, below)[channel] + picture.GetTexel(left, above)[channel] +
                              picture.GetTexel(right, above)[channel];
                    float mean = static_cast<float>(sum) / 4.0f;
                    if (channel == 3)
                        mean *= alphaGain;
                    half.GetTexel(x, y)[channel] = static_cast<uint8_t>(std::min(mean, 255.0f));
                }
            }
        }
        picture = std::move(half);
    }
}

// Bark: ridges that run up the trunk, broken across, with moss in the noise's low parts.
GLuint MakeBark()
{
    Picture picture(128, 256);
    for (int y = 0; y < picture.height; y++) {
        for (int x = 0; x < picture.width; x++) {
            float u = static_cast<float>(x) / static_cast<float>(picture.width);
            float v = static_cast<float>(y) / static_cast<float>(picture.height);
            float ridge = std::abs(SampleFractal(u, v, 16, 4) * 2.0f - 1.0f);
            float shade = std::clamp(0.18f + 1.5f * ridge, 0.0f, 1.0f) * (0.7f + 0.5f * SampleFractal(u, v, 32, 32));
            float moss = std::clamp(SampleFractal(u + 0.37f, v, 4, 4) * 3.0f - 1.5f, 0.0f, 1.0f);
            picture.SetTexel(x, y, std::lerp(0.60f, 0.38f, moss) * shade, std::lerp(0.47f, 0.50f, moss) * shade, std::lerp(0.36f, 0.20f, moss) * shade, 1.0f);
        }
    }
    return UploadTexture(std::move(picture), true, 1.0f, GL_COMPRESSED_RGB_S3TC_DXT1_EXT);
}

// The ground: moss over bare earth.
GLuint MakeGround()
{
    Picture picture(256, 256);
    for (int y = 0; y < picture.height; y++) {
        for (int x = 0; x < picture.width; x++) {
            float u = static_cast<float>(x) / 256.0f;
            float v = static_cast<float>(y) / 256.0f;
            float moss = std::clamp(SampleFractal(u, v, 4, 4) * 3.2f - 1.1f, 0.0f, 1.0f);
            float grain = 0.35f + 0.9f * SampleFractal(u, v, 32, 32);
            picture.SetTexel(x, y, std::lerp(0.55f, 0.36f, moss) * grain, std::lerp(0.38f, 0.50f, moss) * grain, std::lerp(0.20f, 0.14f, moss) * grain, 1.0f);
        }
    }
    return UploadTexture(std::move(picture), true, 1.0f, GL_COMPRESSED_RGB_S3TC_DXT1_EXT);
}

// A spray of leaves on a clear background: pointed ovals in many directions, darker towards their midribs.
GLuint MakeLeaves()
{
    constexpr int SIZE = 256;
    Picture picture(SIZE, SIZE);
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++)
            picture.SetTexel(x, y, 0.42f, 0.55f, 0.16f, 0.0f);
    }
    for (int leaf = 0; leaf < 330; leaf++) {
        float around = PickRandom(0.0f, 2.0f * PI);
        // Lobes of different lengths, so that a spray has a ragged edge.
        float reachOut = 46.0f + 66.0f * SampleNoise(around * 2.2f, 7.0f, 64);
        float distance = std::pow(PickRandom(0.0f, 1.0f), 0.62f) * reachOut;
        float centerX = 128.0f + distance * std::cos(around);
        float centerY = 128.0f + distance * std::sin(around);
        float turn = PickRandom(0.0f, 2.0f * PI);
        float length = PickRandom(7.0f, 12.5f);
        float width = length * PickRandom(0.34f, 0.5f);
        float shade = PickRandom(0.6f, 1.1f);
        float yellow = PickRandom(0.0f, 1.0f);
        int reach = static_cast<int>(length) + 1;
        for (int y = -reach; y <= reach; y++) {
            for (int x = -reach; x <= reach; x++) {
                float along = (static_cast<float>(x) * std::cos(turn) + static_cast<float>(y) * std::sin(turn)) / length;
                float across = (static_cast<float>(y) * std::cos(turn) - static_cast<float>(x) * std::sin(turn)) / width;
                if (std::abs(along) >= 1.0f || std::abs(across) >= (1.0f - along * along))
                    continue;
                float light = shade * (std::abs(across) < 0.09f ? 0.7f : 1.0f);
                int column = static_cast<int>(centerX) + x;
                int row = static_cast<int>(centerY) + y;
                if (column >= 1 && row >= 1 && column < SIZE - 1 && row < SIZE - 1)
                    picture.SetTexel(column, row, std::lerp(0.34f, 0.70f, yellow) * light, std::lerp(0.56f, 0.66f, yellow) * light, 0.16f * light, 1.0f);
            }
        }
    }
    return UploadTexture(std::move(picture), false, 1.12f, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT);
}

// A tuft of grass: curved blades from the bottom edge, thinner and lighter towards their tips.
GLuint MakeGrass()
{
    constexpr int SIZE = 256;
    Picture picture(SIZE, SIZE);
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++)
            picture.SetTexel(x, y, 0.38f, 0.48f, 0.15f, 0.0f);
    }
    for (int blade = 0; blade < 74; blade++) {
        float root = PickRandom(70.0f, 186.0f);
        float lean = (root - 128.0f) * 0.8f + PickRandom(-50.0f, 50.0f);
        float height = PickRandom(80.0f, 246.0f);
        float shade = PickRandom(0.55f, 1.0f);
        for (int y = 0; static_cast<float>(y) < height; y++) {
            float up = static_cast<float>(y) / height;
            float center = root + lean * up * up;
            float halfWidth = 2.7f * (1.0f - up) + 0.4f;
            for (int x = static_cast<int>(center - halfWidth); x <= static_cast<int>(center + halfWidth); x++) {
                if (x >= 1 && x < SIZE - 1)
                    picture.SetTexel(x, y, (0.28f + 0.34f * up) * shade, (0.40f + 0.28f * up) * shade, 0.14f * shade, 1.0f);
            }
        }
    }
    return UploadTexture(std::move(picture), false, 1.12f, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT);
}

// A round glow: white, its alpha and brightness falling off from the centre.
GLuint MakeGlow()
{
    Picture picture(64, 64);
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            float distance = std::hypot(static_cast<float>(x) - 31.5f, static_cast<float>(y) - 31.5f) / 31.0f;
            float glow = std::pow(std::max(1.0f - distance, 0.0f), 2.2f);
            picture.SetTexel(x, y, glow, glow, glow, glow);
        }
    }
    return UploadTexture(std::move(picture), false, 1.0f);
}

// A bank of mist: noise that fades out at every edge.
GLuint MakeMist()
{
    Picture picture(128, 64);
    for (int y = 0; y < picture.height; y++) {
        for (int x = 0; x < picture.width; x++) {
            float u = (static_cast<float>(x) + 0.5f) / 128.0f;
            float v = (static_cast<float>(y) + 0.5f) / 64.0f;
            float edge = std::sin(PI * u) * std::sin(PI * v);
            picture.SetTexel(x, y, 1.0f, 1.0f, 1.0f, edge * edge * std::clamp(SampleFractal(u, v, 4, 2) * 2.0f - 0.35f, 0.0f, 1.0f));
        }
    }
    return UploadTexture(std::move(picture), false, 1.0f);
}

// The pond's ripples: the slopes of waves that tile, as signed offsets.
GLuint MakeRipples()
{
    constexpr int SIZE = 128;
    std::vector<int8_t> offsets(SIZE * SIZE * 2);
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++) {
            float u = static_cast<float>(x) / SIZE;
            float v = static_cast<float>(y) / SIZE;
            constexpr float STEP = 1.0f / SIZE;
            float slopeU = SampleFractal(u + STEP, v, 8, 8) - SampleFractal(u - STEP, v, 8, 8);
            float slopeV = SampleFractal(u, v + STEP, 8, 8) - SampleFractal(u, v - STEP, 8, 8);
            size_t index = static_cast<size_t>(y * SIZE + x) * 2;
            offsets[index] = static_cast<int8_t>(std::clamp(slopeU * 5.0f, -1.0f, 1.0f) * 127.0f);
            offsets[index + 1] = static_cast<int8_t>(std::clamp(slopeV * 5.0f, -1.0f, 1.0f) * 127.0f);
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DSDT8_NV, SIZE, SIZE, 0, GL_DSDT_NV, GL_BYTE, offsets.data());
    return texture;
}

}  // namespace

Textures MakeTextures()
{
    Textures textures;
    textures.bark = MakeBark();
    textures.ground = MakeGround();
    textures.leaves = MakeLeaves();
    textures.grass = MakeGrass();
    textures.glow = MakeGlow();
    textures.mist = MakeMist();
    textures.ripples = MakeRipples();
    return textures;
}

}  // namespace god_rays
