// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Random numbers and tiling noise. The random sequence starts from a fixed seed, so every run makes the same forest.

#pragma once

#include <cstdint>

namespace god_rays {

// A random number from low to high.
[[nodiscard]] float PickRandom(float low, float high);

// Smooth noise from 0 to 1 that repeats every period units.
[[nodiscard]] float SampleNoise(float x, float y, int period);

// Four octaves of noise over a texture coordinate (0 to 1), tiling. One cell count is a multiple of the other.
[[nodiscard]] float SampleFractal(float u, float v, int cellsAcross, int cellsUp);

// Restores the random sequence at the end of its scope, so that what is made inside (trees only the free flight shows)
// does not change what is made after it. Does nothing when separate is false.
class SeparateRandom {
public:
    explicit SeparateRandom(bool separate);
    ~SeparateRandom();
    SeparateRandom(const SeparateRandom &) = delete;
    SeparateRandom &operator=(const SeparateRandom &) = delete;

private:
    bool separate;
    uint32_t saved;
};

}  // namespace god_rays
