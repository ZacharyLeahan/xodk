// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The random sequence and the noise (noise.hpp).

#include "noise.hpp"

#include <algorithm>
#include <cmath>

namespace god_rays {

namespace {

// Where the random sequence is.
uint32_t randomState = 20270101u;

// A value from 0 to 1 for each point of a grid that repeats every period points.
float HashLattice(int x, int y, int period)
{
    auto column = static_cast<uint32_t>(((x % period) + period) % period);
    auto row = static_cast<uint32_t>(((y % period) + period) % period);
    uint32_t hash = column * 374761393u + row * 668265263u + static_cast<uint32_t>(period) * 2246822519u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    return static_cast<float>((hash ^ (hash >> 16)) & 0xFFFF) / 65535.0f;
}

}  // namespace

float PickRandom(float low, float high)
{
    randomState = randomState * 1664525u + 1013904223u;
    return low + (high - low) * static_cast<float>(randomState >> 8) / 16777216.0f;
}

float SampleNoise(float x, float y, int period)
{
    float columnFloor = std::floor(x);
    float rowFloor = std::floor(y);
    int column = static_cast<int>(columnFloor);
    int row = static_cast<int>(rowFloor);
    float across = x - columnFloor;
    float up = y - rowFloor;
    across = across * across * (3.0f - 2.0f * across);
    up = up * up * (3.0f - 2.0f * up);
    float low = std::lerp(HashLattice(column, row, period), HashLattice(column + 1, row, period), across);
    float high = std::lerp(HashLattice(column, row + 1, period), HashLattice(column + 1, row + 1, period), across);
    return std::lerp(low, high, up);
}

float SampleFractal(float u, float v, int cellsAcross, int cellsUp)
{
    float sum = 0.0f;
    float weight = 0.5f;
    for (int octave = 0; octave < 4; octave++) {
        int scale = 1 << octave;
        // One period for both axes: the larger count, a multiple of the smaller.
        int period = std::max(cellsAcross, cellsUp) * scale;
        sum += weight * SampleNoise(u * static_cast<float>(cellsAcross * scale), v * static_cast<float>(cellsUp * scale), period);
        weight *= 0.5f;
    }
    return sum / 0.9375f;
}

SeparateRandom::SeparateRandom(bool separate) : separate(separate), saved(randomState)
{
}

SeparateRandom::~SeparateRandom()
{
    if (separate)
        randomState = saved;
}

}  // namespace god_rays
