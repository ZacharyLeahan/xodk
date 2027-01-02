// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox ADPCM blocks from samples, and loops fitted to whole blocks (xbox_adpcm.h). The step sizes and index changes are
// the IMA ADPCM standard's (IMA Digital Audio Focus and Technical Working Groups, 1992).

#include "xbox_adpcm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace adpcm_encoder {

// --- Encoding

namespace {

constexpr std::array<int32_t, 89> STEP_SIZES = {
    7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,   23,   25,   28,    31,    34,    37,    41,    45,    50,    55,    60,
    66,   73,   80,   88,   97,   107,  118,  130,  143,  157,  173,  190,  209,  230,  253,   279,   307,   337,   371,   408,   449,   494,   544,
    598,  658,  724,  796,  876,  963,  1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
constexpr int32_t STEP_COUNT = static_cast<int32_t>(STEP_SIZES.size());
constexpr std::array<int32_t, 8> INDEX_CHANGES = {-1, -1, -1, -1, 2, 4, 6, 8};
constexpr uint8_t CODE_COUNT = 16;
constexpr uint8_t SIGN_BIT = 8;
constexpr size_t HEADER_BYTES = 4;
constexpr size_t INTERLEAVED_BYTES = 4;  // a channel's codes in a row in a stereo block
constexpr uint64_t UNREACHED = std::numeric_limits<uint64_t>::max();

using BlockSamples = std::array<int16_t, SAMPLES_PER_BLOCK>;

// One channel's part of a block before it is packed.
struct ChannelBlock {
    int16_t firstSample = 0;
    uint8_t stepIndex = 0;
    std::array<uint8_t, SAMPLES_PER_BLOCK> codes{};
    uint64_t squaredError = 0;
};

// What a code adds to the decoder's sample at a step index.
int32_t CodeDifference(int32_t stepIndex, uint8_t code)
{
    int32_t step = STEP_SIZES[static_cast<size_t>(stepIndex)];
    int32_t difference = step >> 3;
    if ((code & 1) != 0)
        difference += step >> 2;
    if ((code & 2) != 0)
        difference += step >> 1;
    if ((code & 4) != 0)
        difference += step;
    return (code & SIGN_BIT) != 0 ? -difference : difference;
}

int32_t DecodeSample(int32_t previous, int32_t stepIndex, uint8_t code)
{
    return std::clamp(previous + CodeDifference(stepIndex, code), -32768, 32767);
}

int32_t NextStepIndex(int32_t stepIndex, uint8_t code)
{
    return std::clamp(stepIndex + INDEX_CHANGES[code & 7], 0, STEP_COUNT - 1);
}

uint64_t SquaredError(int32_t decoded, int32_t sample)
{
    int64_t error = decoded - sample;
    return static_cast<uint64_t>(error * error);
}

// The best way found to reach a step index at a sample: what the decoder holds there and the error so far.
struct Path {
    int32_t decoded = 0;
    uint64_t error = UNREACHED;
};

// The code a path took to its sample, and the step index it came from.
struct Step {
    uint8_t code = 0;
    uint8_t previousIndex = 0;
};

// Finds the start index and codes with the least squared error over the block, keeping the best path to each step index
// at every sample. following is the sample after the block: the last code leads to it. The APU does not play that code
// (tests/apu_adpcm on a 1.6, 2026-12-31), but some PC decoders do, and with this value they run on into the next block.
ChannelBlock EncodeChannelBlock(const BlockSamples &samples, int16_t following)
{
    std::array<Path, STEP_SIZES.size()> paths;
    std::array<std::array<Step, STEP_SIZES.size()>, SAMPLES_PER_BLOCK> steps{};
    for (Path &path : paths)
        path = Path{samples[0], 0};
    for (size_t sample = 1; sample < SAMPLES_PER_BLOCK; sample++) {
        std::array<Path, STEP_SIZES.size()> nextPaths;
        for (int32_t index = 0; index < STEP_COUNT; index++) {
            const Path &path = paths[static_cast<size_t>(index)];
            if (path.error == UNREACHED)
                continue;
            for (uint8_t code = 0; code < CODE_COUNT; code++) {
                int32_t decoded = DecodeSample(path.decoded, index, code);
                uint64_t error = path.error + SquaredError(decoded, samples[sample]);
                auto next = static_cast<size_t>(NextStepIndex(index, code));
                if (error < nextPaths[next].error) {
                    nextPaths[next] = Path{decoded, error};
                    steps[sample][next] = Step{code, static_cast<uint8_t>(index)};
                }
            }
        }
        paths = nextPaths;
    }

    auto best = std::min_element(paths.begin(), paths.end(), [](const Path &left, const Path &right) {
        return left.error < right.error;
    });
    ChannelBlock block;
    block.firstSample = samples[0];
    block.squaredError = best->error;
    auto index = static_cast<uint8_t>(best - paths.begin());
    uint64_t followingError = UNREACHED;
    for (uint8_t code = 0; code < CODE_COUNT; code++) {
        uint64_t error = SquaredError(DecodeSample(best->decoded, index, code), following);
        if (error < followingError) {
            followingError = error;
            block.codes[SAMPLES_PER_BLOCK - 1] = code;
        }
    }
    for (size_t sample = SAMPLES_PER_BLOCK - 1; sample > 0; sample--) {
        block.codes[sample - 1] = steps[sample][index].code;
        index = steps[sample][index].previousIndex;
    }
    block.stepIndex = index;
    return block;
}

// Writes a channel's part into the block of all channels at bytes.
void PackChannelBlock(const ChannelBlock &block, size_t channel, size_t channels, uint8_t *bytes)
{
    uint8_t *header = bytes + channel * HEADER_BYTES;
    auto firstSample = static_cast<uint16_t>(block.firstSample);
    header[0] = static_cast<uint8_t>(firstSample & 0xFF);
    header[1] = static_cast<uint8_t>(firstSample >> 8);
    header[2] = block.stepIndex;
    header[3] = 0;
    for (size_t pair = 0; pair < SAMPLES_PER_BLOCK / 2; pair++) {
        size_t group = pair / INTERLEAVED_BYTES * channels + channel;
        uint8_t codes = static_cast<uint8_t>(block.codes[pair * 2] | block.codes[pair * 2 + 1] << 4);
        bytes[channels * HEADER_BYTES + group * INTERLEAVED_BYTES + pair % INTERLEAVED_BYTES] = codes;
    }
}

}  // namespace

EncodedSound Encode(std::span<const int16_t> samples, size_t channels, SoundEnd end)
{
    size_t frames = samples.size() / channels;
    size_t blockCount = (frames + SAMPLES_PER_BLOCK - 1) / SAMPLES_PER_BLOCK;
    EncodedSound sound;
    sound.blocks.resize(blockCount * BLOCK_BYTES * channels);
    auto sampleAt = [&](size_t frame, size_t channel) -> int16_t {
        if (frame >= frames && end == SoundEnd::SILENCE)
            return 0;
        return samples[frame % frames * channels + channel];
    };
    double signal = 0.0;
    double noise = 0.0;
    for (size_t block = 0; block < blockCount; block++) {
        for (size_t channel = 0; channel < channels; channel++) {
            BlockSamples blockSamples;
            for (size_t sample = 0; sample < SAMPLES_PER_BLOCK; sample++) {
                blockSamples[sample] = sampleAt(block * SAMPLES_PER_BLOCK + sample, channel);
                signal += static_cast<double>(blockSamples[sample]) * blockSamples[sample];
            }
            ChannelBlock encoded = EncodeChannelBlock(blockSamples, sampleAt((block + 1) * SAMPLES_PER_BLOCK, channel));
            noise += static_cast<double>(encoded.squaredError);
            PackChannelBlock(encoded, channel, channels, sound.blocks.data() + block * BLOCK_BYTES * channels);
        }
    }
    sound.signalToNoise = noise > 0.0 ? 10.0 * std::log10(signal / noise) : std::numeric_limits<double>::infinity();
    return sound;
}

// --- Loops of whole blocks

namespace {

// The resampling filter: a sinc under a Kaiser window, this many zero crossings to each side.
constexpr double FILTER_CROSSINGS = 32.0;
constexpr double KAISER_BETA = 9.0;

// The modified Bessel function of the first kind and order 0, by its series.
double BesselI0(double value)
{
    double sum = 1.0;
    double term = 1.0;
    for (int order = 1; order < 40; order++) {
        term *= (value / (2.0 * order)) * (value / (2.0 * order));
        sum += term;
    }
    return sum;
}

// The filter at a distance in input samples, for a cutoff given as a part of the input's bandwidth.
double FilterWeight(double distance, double cutoff)
{
    double scaled = distance * cutoff;
    double position = scaled / FILTER_CROSSINGS;
    if (std::abs(position) >= 1.0)
        return 0.0;
    double angle = std::numbers::pi * scaled;
    double sinc = std::abs(angle) < 1e-9 ? 1.0 : std::sin(angle) / angle;
    return sinc * BesselI0(KAISER_BETA * std::sqrt(1.0 - position * position));
}

}  // namespace

size_t WholeBlockFrames(size_t frames)
{
    return std::max<size_t>((frames + SAMPLES_PER_BLOCK / 2) / SAMPLES_PER_BLOCK, 1) * SAMPLES_PER_BLOCK;
}

std::vector<int16_t> ResampleLoop(std::span<const int16_t> samples, size_t channels, size_t outputFrames)
{
    size_t frames = samples.size() / channels;
    if (frames == outputFrames)
        return {samples.begin(), samples.end()};
    double cutoff = std::min(1.0, static_cast<double>(outputFrames) / static_cast<double>(frames));
    auto reach = static_cast<int64_t>(std::ceil(FILTER_CROSSINGS / cutoff));
    auto period = static_cast<int64_t>(frames);
    std::vector<int16_t> output(outputFrames * channels);
    for (size_t frame = 0; frame < outputFrames; frame++) {
        uint64_t scaledPosition = static_cast<uint64_t>(frame) * frames;
        auto nearest = static_cast<int64_t>(scaledPosition / outputFrames);
        double fraction = static_cast<double>(scaledPosition % outputFrames) / static_cast<double>(outputFrames);
        std::array<double, 2> sums{};
        double weightSum = 0.0;
        for (int64_t offset = -reach; offset <= reach + 1; offset++) {
            double weight = FilterWeight(static_cast<double>(offset) - fraction, cutoff);
            int64_t source = ((nearest + offset) % period + period) % period;
            weightSum += weight;
            for (size_t channel = 0; channel < channels; channel++)
                sums[channel] += weight * samples[static_cast<size_t>(source) * channels + channel];
        }
        for (size_t channel = 0; channel < channels; channel++)
            output[frame * channels + channel] = static_cast<int16_t>(std::clamp(std::lround(sums[channel] / weightSum), -32768L, 32767L));
    }
    return output;
}

}  // namespace adpcm_encoder
