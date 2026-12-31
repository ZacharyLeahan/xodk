// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// tools/adpcm_encoder on this machine: its blocks, decoded here by a decoder of the test's own, give the sound back at
// the quality it reports; each block starts with its exact first sample and its last code leads to the next block's;
// lengths that are no whole number of blocks are padded with silence or, for a loop, resampled without a jump at the
// loop point; and the tool writes the WAV file its header comment describes, or none and a non-zero exit code.
//
//     adpcm_encoder_host ADPCM_ENCODER

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include "xbox_adpcm.h"

using adpcm_encoder::BLOCK_BYTES;
using adpcm_encoder::EncodedSound;
using adpcm_encoder::SAMPLES_PER_BLOCK;
using adpcm_encoder::SoundEnd;

namespace {

constexpr double SAMPLE_RATE = 22050.0;
// The samples a block's header and all of its codes stand for: the last one is the sample after the block.
constexpr size_t DECODED_PER_BLOCK = SAMPLES_PER_BLOCK + 1;

int passed = 0;
int failed = 0;

void Check(const char *name, bool condition, double value = 0.0)
{
    (condition ? passed : failed)++;
    std::printf("adpcm_encoder_host: %s %s (%.2f)\n", condition ? "PASS" : "FAIL", name, value);
}

// --- Decoding

// One channel of a block as IMA ADPCM's reference algorithm decodes it, the step sizes from their published formula's
// table: the header's sample, then one for each code. Empty when the header is not valid.
std::vector<int> DecodeBlock(const uint8_t *block, size_t channel, size_t channels)
{
    static constexpr std::array<int, 89> STEPS = {
        7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,    34,   37,
        41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,   157,   173,   190,  209,
        230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,   1060, 1166,
        1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894, 6484,
        7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
    };
    static constexpr std::array<int, 8> CHANGES = {-1, -1, -1, -1, 2, 4, 6, 8};
    const uint8_t *header = block + channel * 4;
    int value = static_cast<int16_t>(header[0] | header[1] << 8);
    int index = header[2];
    if (index >= static_cast<int>(STEPS.size()) || header[3] != 0)
        return {};
    std::vector<int> samples = {value};
    for (size_t code = 0; code < SAMPLES_PER_BLOCK; code++) {
        size_t byte = channels * 4 + code / 8 * channels * 4 + channel * 4 + code % 8 / 2;
        int bits = code % 2 == 0 ? block[byte] & 15 : block[byte] >> 4;
        int step = STEPS[static_cast<size_t>(index)];
        int difference = step / 8 + ((bits & 4) != 0 ? step : 0) + ((bits & 2) != 0 ? step / 2 : 0) + ((bits & 1) != 0 ? step / 4 : 0);
        value = std::clamp((bits & 8) != 0 ? value - difference : value + difference, -32768, 32767);
        index = std::clamp(index + CHANGES[static_cast<size_t>(bits & 7)], 0, 88);
        samples.push_back(value);
    }
    return samples;
}

// A channel of all blocks, 64 samples a block; empty when a header is not valid.
std::vector<int> Decode(std::span<const uint8_t> blocks, size_t channel, size_t channels)
{
    std::vector<int> samples;
    for (size_t position = 0; position < blocks.size(); position += BLOCK_BYTES * channels) {
        std::vector<int> block = DecodeBlock(blocks.data() + position, channel, channels);
        if (block.size() != DECODED_PER_BLOCK)
            return {};
        samples.insert(samples.end(), block.begin(), block.end() - 1);
    }
    return samples;
}

double SignalToNoise(std::span<const int16_t> sound, size_t channels, std::span<const uint8_t> blocks)
{
    double signal = 0.0;
    double noise = 0.0;
    for (size_t channel = 0; channel < channels; channel++) {
        std::vector<int> decoded = Decode(blocks, channel, channels);
        for (size_t frame = 0; frame < decoded.size(); frame++) {
            double sample = frame * channels < sound.size() ? sound[frame * channels + channel] : 0.0;
            signal += sample * sample;
            noise += (decoded[frame] - sample) * (decoded[frame] - sample);
        }
    }
    return 10.0 * std::log10(signal / noise);
}

// --- Sounds

std::vector<int16_t> Sine(size_t frames, double cycles, double amplitude)
{
    std::vector<int16_t> samples(frames);
    for (size_t frame = 0; frame < frames; frame++)
        samples[frame] = static_cast<int16_t>(std::lround(amplitude * std::sin(2.0 * std::numbers::pi * cycles * static_cast<double>(frame)
                                                                               / static_cast<double>(frames))));
    return samples;
}

// A decaying burst of noise, the same on every machine.
std::vector<int16_t> Burst(size_t frames)
{
    std::vector<int16_t> samples(frames);
    uint32_t state = 1;
    for (size_t frame = 0; frame < frames; frame++) {
        state = state * 1664525 + 1013904223;
        samples[frame] = static_cast<int16_t>((static_cast<int32_t>(state >> 16) - 32768) * std::exp(-8.0 * static_cast<double>(frame) / SAMPLE_RATE));
    }
    return samples;
}

// --- Checks of the encoder

void TestQuality()
{
    std::vector<int16_t> sine = Sine(22016, 440.0, 12000.0);
    EncodedSound encoded = adpcm_encoder::Encode(sine, 1, SoundEnd::SILENCE);
    double quality = SignalToNoise(sine, 1, encoded.blocks);
    Check("a 440 Hz sine decodes at over 38 dB", quality > 38.0, quality);
    Check("the reported signal to noise is the decoded one", std::abs(quality - encoded.signalToNoise) < 0.01, encoded.signalToNoise);
    Check("a second of sound takes 36 bytes for every 64 samples", encoded.blocks.size() == 22016 / 64 * 36);

    std::vector<int16_t> burst = Burst(22050);
    double burstQuality = SignalToNoise(burst, 1, adpcm_encoder::Encode(burst, 1, SoundEnd::SILENCE).blocks);
    Check("a burst of noise decodes at over 14 dB", burstQuality > 14.0, burstQuality);

    // Full scale from one sample to the next: the predictor's clamping.
    std::vector<int16_t> square(6400);
    for (size_t frame = 0; frame < square.size(); frame++)
        square[frame] = frame / 50 % 2 == 0 ? 32767 : -32768;
    double squareQuality = SignalToNoise(square, 1, adpcm_encoder::Encode(square, 1, SoundEnd::SILENCE).blocks);
    Check("a full-scale square wave decodes at over 12 dB", squareQuality > 12.0, squareQuality);

    std::vector<int16_t> silence(640);
    EncodedSound silent = adpcm_encoder::Encode(silence, 1, SoundEnd::SILENCE);
    std::vector<int> decoded = Decode(silent.blocks, 0, 1);
    Check("silence decodes to silence", decoded.size() == 640 && std::ranges::count(decoded, 0) == 640 && std::isinf(silent.signalToNoise));
}

void TestStereo()
{
    std::vector<int16_t> left = Sine(6400, 100.0, 12000.0);
    std::vector<int16_t> right = Burst(6400);
    std::vector<int16_t> both(left.size() * 2);
    for (size_t frame = 0; frame < left.size(); frame++) {
        both[frame * 2] = left[frame];
        both[frame * 2 + 1] = right[frame];
    }
    std::vector<uint8_t> blocks = adpcm_encoder::Encode(both, 2, SoundEnd::SILENCE).blocks;
    Check("a stereo channel decodes as the same sound in mono does",
          Decode(blocks, 0, 2) == Decode(adpcm_encoder::Encode(left, 1, SoundEnd::SILENCE).blocks, 0, 1)
              && Decode(blocks, 1, 2) == Decode(adpcm_encoder::Encode(right, 1, SoundEnd::SILENCE).blocks, 0, 1));
}

// Every block's first sample is exact, and its last code comes close to the sample after it (the loop's first one after
// the last block), so a decoder that plays that code too has no jump there.
void TestBlockEdges()
{
    std::vector<int16_t> sine = Sine(6400, 60.0, 12000.0);
    std::vector<uint8_t> blocks = adpcm_encoder::Encode(sine, 1, SoundEnd::LOOP).blocks;
    bool exact = true;
    int furthest = 0;
    for (size_t block = 0; block < blocks.size() / BLOCK_BYTES; block++) {
        std::vector<int> decoded = DecodeBlock(blocks.data() + block * BLOCK_BYTES, 0, 1);
        exact = exact && decoded.size() == DECODED_PER_BLOCK && decoded.front() == sine[block * SAMPLES_PER_BLOCK];
        if (exact)
            furthest = std::max(furthest, std::abs(decoded.back() - sine[(block + 1) * SAMPLES_PER_BLOCK % sine.size()]));
    }
    Check("every block starts with its exact first sample", exact);
    Check("every block's last code leads to the next block's first sample", exact && furthest < 400, furthest);
}

void TestPadding()
{
    std::vector<int16_t> sine = Sine(100, 3.0, 12000.0);
    std::vector<int> decoded = Decode(adpcm_encoder::Encode(sine, 1, SoundEnd::SILENCE).blocks, 0, 1);
    int loudest = 0;
    for (size_t frame = 110; frame < decoded.size(); frame++)
        loudest = std::max(loudest, std::abs(decoded[frame]));
    Check("100 samples take two blocks, silent after the sound", decoded.size() == 128 && loudest < 300, loudest);
    std::vector<int16_t> one = {5000};
    Check("one sample takes one block", Decode(adpcm_encoder::Encode(one, 1, SoundEnd::SILENCE).blocks, 0, 1).size() == 64);
}

// A periodic sound resampled to whole blocks is the same cycles over the new length, its loop point included.
void TestLoop()
{
    Check("whole blocks: 1, 95, 96, 6400 samples",
          adpcm_encoder::WholeBlockFrames(1) == 64 && adpcm_encoder::WholeBlockFrames(95) == 64 && adpcm_encoder::WholeBlockFrames(96) == 128
              && adpcm_encoder::WholeBlockFrames(6400) == 6400);
    for (size_t frames : {6375UL, 6425UL, 90UL}) {
        double cycles = frames == 90 ? 3.0 : 200.0;
        std::vector<int16_t> sine = Sine(frames, cycles, 12000.0);
        size_t wholeFrames = adpcm_encoder::WholeBlockFrames(frames);
        std::vector<int16_t> resampled = adpcm_encoder::ResampleLoop(sine, 1, wholeFrames);
        std::vector<int16_t> expected = Sine(wholeFrames, cycles, 12000.0);
        int furthest = resampled.size() == expected.size() ? 0 : 65535;
        for (size_t frame = 0; frame < std::min(resampled.size(), expected.size()); frame++)
            furthest = std::max(furthest, std::abs(resampled[frame] - expected[frame]));
        std::string name = "a loop of " + std::to_string(frames) + " samples resampled to " + std::to_string(wholeFrames) + " keeps its cycles";
        Check(name.c_str(), furthest <= 4, furthest);
    }
    std::vector<int16_t> whole = Sine(6400, 200.0, 12000.0);
    Check("a loop of whole blocks is not resampled", adpcm_encoder::ResampleLoop(whole, 1, 6400) == whole);
}

// --- Checks of the tool

void Append(std::vector<uint8_t> *bytes, uint32_t value, size_t count)
{
    for (size_t index = 0; index < count; index++)
        bytes->push_back(static_cast<uint8_t>(value >> (8 * index)));
}

void AppendName(std::vector<uint8_t> *bytes, const char *name)
{
    bytes->insert(bytes->end(), name, name + 4);
}

// A PCM WAV file, with a chunk of odd length between "fmt " and "data".
std::vector<uint8_t> MakePCMFile(std::span<const int16_t> samples, uint32_t channels, uint32_t bitsPerSample)
{
    std::vector<uint8_t> file;
    AppendName(&file, "RIFF");
    Append(&file, static_cast<uint32_t>(48 + samples.size() * 2), 4);
    AppendName(&file, "WAVE");
    AppendName(&file, "fmt ");
    Append(&file, 16, 4);
    Append(&file, 1, 2);
    Append(&file, channels, 2);
    Append(&file, 22050, 4);
    Append(&file, 22050 * channels * bitsPerSample / 8, 4);
    Append(&file, channels * bitsPerSample / 8, 2);
    Append(&file, bitsPerSample, 2);
    AppendName(&file, "note");
    Append(&file, 3, 4);
    Append(&file, 0, 4);
    AppendName(&file, "data");
    Append(&file, static_cast<uint32_t>(samples.size() * 2), 4);
    for (int16_t sample : samples)
        Append(&file, static_cast<uint16_t>(sample), 2);
    return file;
}

void Write(const char *path, std::span<const uint8_t> contents)
{
    std::FILE *file = std::fopen(path, "wb");
    if (file == nullptr)
        return;
    std::fwrite(contents.data(), 1, contents.size(), file);
    std::fclose(file);
}

std::vector<uint8_t> Read(const char *path)
{
    std::vector<uint8_t> contents;
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return contents;
    for (int byte = std::fgetc(file); byte != EOF; byte = std::fgetc(file))
        contents.push_back(static_cast<uint8_t>(byte));
    std::fclose(file);
    return contents;
}

// Runs the tool on input with the output removed first; whether it said it succeeded.
bool RunTool(const std::string &tool, std::span<const uint8_t> input, const char *options)
{
    Write("input.wav", input);
    std::remove("output.wav");
    std::string command = tool + " " + options + " input.wav output.wav";
    return std::system(command.c_str()) == 0;
}

void TestTool(const std::string &tool)
{
    constexpr size_t DATA_OFFSET = 60;
    std::vector<int16_t> sine = Sine(1000, 20.0, 12000.0);
    std::vector<uint8_t> input = MakePCMFile(sine, 1, 16);
    bool done = RunTool(tool, input, "");
    std::vector<uint8_t> first = Read("output.wav");
    std::vector<uint8_t> blocks = adpcm_encoder::Encode(sine, 1, SoundEnd::SILENCE).blocks;
    std::vector<uint8_t> header;
    AppendName(&header, "RIFF");
    Append(&header, static_cast<uint32_t>(DATA_OFFSET - 8 + blocks.size()), 4);
    AppendName(&header, "WAVE");
    AppendName(&header, "fmt ");
    Append(&header, 20, 4);
    Append(&header, 0x0069, 2);
    Append(&header, 1, 2);
    Append(&header, 22050, 4);
    Append(&header, 22050 * 36 / 64, 4);
    Append(&header, 36, 2);
    Append(&header, 4, 2);
    Append(&header, 2, 2);
    Append(&header, 64, 2);
    AppendName(&header, "fact");
    Append(&header, 4, 4);
    Append(&header, 1000, 4);
    AppendName(&header, "data");
    Append(&header, static_cast<uint32_t>(blocks.size()), 4);
    std::vector<uint8_t> expected = header;
    expected.insert(expected.end(), blocks.begin(), blocks.end());
    Check("the tool writes the header, the sample count and the encoder's blocks", done && first == expected);
    Check("the same input gives the same file", RunTool(tool, input, "") && Read("output.wav") == first);

    done = RunTool(tool, input, "--loop");
    std::vector<uint8_t> looped = Read("output.wav");
    Check("--loop gives 1000 samples 16 whole blocks and counts all of them",
          done && looped.size() == DATA_OFFSET + 16 * BLOCK_BYTES && looped[48] == 0 && looped[49] == 4);

    Check("stereo has blocks of 72 bytes", RunTool(tool, MakePCMFile(sine, 2, 16), "") && Read("output.wav").size() == DATA_OFFSET + 8 * 2 * BLOCK_BYTES);

    std::vector<uint8_t> truncated(input.begin(), input.end() - 100);
    struct Refusal {
        const char *name;
        std::vector<uint8_t> input;
        const char *options;
    };
    const Refusal refusals[] = {
        {"8-bit samples", MakePCMFile(sine, 1, 8), ""},
        {"three channels", MakePCMFile(std::span(sine).first(999), 3, 16), ""},
        {"a cut-off file", truncated, ""},
        {"a file with no samples", MakePCMFile({}, 1, 16), ""},
        {"its own output", first, ""},
        {"an empty file", {}, ""},
        {"an unknown option", input, "--louder"},
    };
    for (const Refusal &refusal : refusals) {
        std::string name = std::string("the tool refuses ") + refusal.name + " and writes nothing";
        Check(name.c_str(), !RunTool(tool, refusal.input, refusal.options) && Read("output.wav").empty());
    }
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: adpcm_encoder_host ADPCM_ENCODER\n");
        return 2;
    }
    TestQuality();
    TestStereo();
    TestBlockEdges();
    TestPadding();
    TestLoop();
    TestTool(argv[1]);
    std::printf("adpcm_encoder_host: done, %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
