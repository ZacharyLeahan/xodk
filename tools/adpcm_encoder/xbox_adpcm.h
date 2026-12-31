// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Encoding 16-bit samples as Xbox ADPCM, the format the APU's voices decode (apu::Codec::ADPCM): IMA ADPCM in blocks of
// 64 samples, 36 bytes a channel. A channel's part of a block starts with a header (its first sample as it is, the step
// index, a zero byte) and has 64 four-bit codes, low half of a byte first; in a stereo block the two headers come first,
// then four bytes of codes of each channel in turn (https://xboxdevwiki.net/Xbox_ADPCM). No block depends on another.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace adpcm_encoder {

inline constexpr size_t SAMPLES_PER_BLOCK = 64;
inline constexpr size_t BLOCK_BYTES = 36;  // a channel's

// What follows a sound's last sample.
enum class SoundEnd : uint8_t {
    SILENCE,  // it plays once: the last block is filled up with zero samples
    LOOP,     // its first sample: it must be a whole number of blocks
};

struct EncodedSound {
    std::vector<uint8_t> blocks;
    double signalToNoise = 0.0;  // in dB, over the whole sound; infinite when the blocks decode to exactly the samples
};

// Encodes interleaved samples of 1 or 2 channels. The same samples give the same blocks on every machine.
EncodedSound Encode(std::span<const int16_t> samples, size_t channels, SoundEnd end);

// The whole number of blocks nearest to frames, in samples of a channel, at least one block.
size_t WholeBlockFrames(size_t frames);

// A looping sound of 1 or 2 interleaved channels stretched or squeezed to outputFrames samples of a channel. It is taken
// as periodic, so its end still runs into its start. A sound of that length already comes back as it is.
std::vector<int16_t> ResampleLoop(std::span<const int16_t> samples, size_t channels, size_t outputFrames);

}  // namespace adpcm_encoder
