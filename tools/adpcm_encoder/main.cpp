// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// adpcm_encoder: a 16-bit PCM WAV file (mono or stereo) into a WAV file of Xbox ADPCM (format tag 0x0069) at the same
// sample rate, on the build machine: 28% of the size, decoded by the APU's voices (apu::Codec::ADPCM) at no CPU cost.
//
//     adpcm_encoder [--loop] INPUT.wav OUTPUT.wav
//
//     --loop     the sound loops: its length is changed to the nearest whole number of 64-sample blocks by resampling,
//                so nothing is added between its end and its start. Without it the last block is filled up with silence.
//
// The output's chunks are "fmt ", "fact" (the samples of each channel without the silence added) and "data". Exit code 0
// when the file was written, 1 when the input cannot be encoded or a file not read or written, 2 for a wrong command
// line; no output file is left on a failure.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xbox_adpcm.h"

namespace {

constexpr uint16_t WAV_FORMAT_PCM = 0x0001;
constexpr uint16_t WAV_FORMAT_XBOX_ADPCM = 0x0069;
constexpr uint16_t WAV_FORMAT_EXTENSIBLE = 0xFFFE;
constexpr size_t RIFF_HEADER_BYTES = 12;
constexpr size_t CHUNK_HEADER_BYTES = 8;
constexpr size_t PCM_FORMAT_BYTES = 16;
constexpr size_t SUBFORMAT_OFFSET = 24;  // in an extensible "fmt " chunk; its first two bytes are the format tag
constexpr size_t EXTENSIBLE_FORMAT_BYTES = 40;
constexpr double CENTS_PER_OCTAVE = 1200.0;

struct Options {
    bool loop = false;
    std::string input;
    std::string output;
};

struct Sound {
    uint32_t sampleRate = 0;
    uint16_t channels = 0;
    std::vector<int16_t> samples;  // interleaved
};

struct FileCloser {
    void operator()(std::FILE *file) const
    {
        std::fclose(file);
    }
};
using File = std::unique_ptr<std::FILE, FileCloser>;

void PrintUsage()
{
    std::fprintf(stderr, "usage: adpcm_encoder [--loop] INPUT.wav OUTPUT.wav\n"
                         "Encodes a 16-bit PCM WAV file, mono or stereo, as Xbox ADPCM (format tag 0x0069) at the same sample rate.\n"
                         "  --loop  resample a looping sound to a whole number of 64-sample blocks instead of padding it with silence\n");
}

std::optional<Options> ReadOptions(std::span<char *> arguments)
{
    Options options;
    std::vector<std::string> files;
    for (std::string_view argument : arguments) {
        if (argument == "--loop") {
            options.loop = true;
        } else if (argument == "--help" || argument == "-h") {
            return std::nullopt;
        } else if (argument.starts_with("--")) {
            std::fprintf(stderr, "adpcm_encoder: unknown option %s\n", std::string(argument).c_str());
            return std::nullopt;
        } else {
            files.emplace_back(argument);
        }
    }
    if (files.size() != 2)
        return std::nullopt;
    options.input = files[0];
    options.output = files[1];
    return options;
}

// --- Reading

uint16_t ReadU16(const uint8_t *bytes)
{
    return static_cast<uint16_t>(bytes[0] | bytes[1] << 8);
}

uint32_t ReadU32(const uint8_t *bytes)
{
    return ReadU16(bytes) | static_cast<uint32_t>(ReadU16(bytes + 2)) << 16;
}

std::optional<std::vector<uint8_t>> ReadFile(const std::string &path)
{
    File file(std::fopen(path.c_str(), "rb"));
    if (file == nullptr)
        return std::nullopt;
    std::vector<uint8_t> contents;
    std::vector<uint8_t> part(65536);
    while (size_t count = std::fread(part.data(), 1, part.size(), file.get()))
        contents.insert(contents.end(), part.begin(), part.begin() + static_cast<ptrdiff_t>(count));
    if (std::ferror(file.get()) != 0)
        return std::nullopt;
    return contents;
}

bool HasName(const uint8_t *bytes, std::string_view name)
{
    return std::equal(name.begin(), name.end(), bytes, [](char letter, uint8_t byte) {
        return static_cast<uint8_t>(letter) == byte;
    });
}

// The contents of the first chunk with this name; no value when the file has none or it is cut short.
std::optional<std::span<const uint8_t>> FindChunk(std::span<const uint8_t> file, std::string_view name)
{
    size_t position = RIFF_HEADER_BYTES;
    while (file.size() >= position + CHUNK_HEADER_BYTES) {
        const uint8_t *header = file.data() + position;
        size_t bytes = ReadU32(header + 4);
        position += CHUNK_HEADER_BYTES;
        if (bytes > file.size() - position)
            return std::nullopt;
        if (HasName(header, name))
            return file.subspan(position, bytes);
        position = std::min(position + bytes + bytes % 2, file.size());
    }
    return std::nullopt;
}

// Reads the sound from a WAV file's contents; the reason it cannot be encoded, or null.
const char *ReadSound(std::span<const uint8_t> file, Sound *sound)
{
    if (file.size() < RIFF_HEADER_BYTES || !HasName(file.data(), "RIFF") || !HasName(file.data() + 8, "WAVE"))
        return "not a WAV file";
    std::optional<std::span<const uint8_t>> format = FindChunk(file, "fmt ");
    if (!format || format->size() < PCM_FORMAT_BYTES)
        return "no complete \"fmt \" chunk";
    uint16_t tag = ReadU16(format->data());
    if (tag == WAV_FORMAT_EXTENSIBLE && format->size() >= EXTENSIBLE_FORMAT_BYTES)
        tag = ReadU16(format->data() + SUBFORMAT_OFFSET);
    sound->channels = ReadU16(format->data() + 2);
    sound->sampleRate = ReadU32(format->data() + 4);
    uint16_t bitsPerSample = ReadU16(format->data() + 14);
    if (tag != WAV_FORMAT_PCM || bitsPerSample != 16)
        return "not 16-bit PCM";
    if (sound->channels != 1 && sound->channels != 2)
        return "not mono or stereo";
    if (sound->sampleRate == 0)
        return "its sample rate is 0";
    std::optional<std::span<const uint8_t>> data = FindChunk(file, "data");
    if (!data)
        return "no complete \"data\" chunk";
    size_t frameBytes = sizeof(int16_t) * sound->channels;
    if (data->empty())
        return "it has no samples";
    if (data->size() % frameBytes != 0)
        return "its \"data\" chunk ends inside a sample";
    sound->samples.resize(data->size() / sizeof(int16_t));
    for (size_t index = 0; index < sound->samples.size(); index++)
        sound->samples[index] = static_cast<int16_t>(ReadU16(data->data() + index * sizeof(int16_t)));
    return nullptr;
}

// --- Writing

void AppendName(std::vector<uint8_t> *file, std::string_view name)
{
    file->insert(file->end(), name.begin(), name.end());
}

void AppendU16(std::vector<uint8_t> *file, size_t value)
{
    file->push_back(static_cast<uint8_t>(value & 0xFF));
    file->push_back(static_cast<uint8_t>(value >> 8 & 0xFF));
}

void AppendU32(std::vector<uint8_t> *file, size_t value)
{
    AppendU16(file, value & 0xFFFF);
    AppendU16(file, value >> 16 & 0xFFFF);
}

std::vector<uint8_t> MakeADPCMFile(const Sound &sound, std::span<const uint8_t> blocks)
{
    constexpr size_t FORMAT_BYTES = 20;
    constexpr size_t FACT_BYTES = 4;
    constexpr size_t BITS_PER_SAMPLE = 4;
    constexpr size_t EXTRA_FORMAT_BYTES = 2;
    size_t blockBytes = adpcm_encoder::BLOCK_BYTES * sound.channels;
    std::vector<uint8_t> file;
    AppendName(&file, "RIFF");
    AppendU32(&file, 4 + CHUNK_HEADER_BYTES + FORMAT_BYTES + CHUNK_HEADER_BYTES + FACT_BYTES + CHUNK_HEADER_BYTES + blocks.size());
    AppendName(&file, "WAVE");
    AppendName(&file, "fmt ");
    AppendU32(&file, FORMAT_BYTES);
    AppendU16(&file, WAV_FORMAT_XBOX_ADPCM);
    AppendU16(&file, sound.channels);
    AppendU32(&file, sound.sampleRate);
    AppendU32(&file, sound.sampleRate * blockBytes / adpcm_encoder::SAMPLES_PER_BLOCK);
    AppendU16(&file, blockBytes);
    AppendU16(&file, BITS_PER_SAMPLE);
    AppendU16(&file, EXTRA_FORMAT_BYTES);
    AppendU16(&file, adpcm_encoder::SAMPLES_PER_BLOCK);
    AppendName(&file, "fact");
    AppendU32(&file, FACT_BYTES);
    AppendU32(&file, sound.samples.size() / sound.channels);
    AppendName(&file, "data");
    AppendU32(&file, blocks.size());
    file.insert(file.end(), blocks.begin(), blocks.end());
    return file;
}

bool WriteFile(const std::string &path, std::span<const uint8_t> contents)
{
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    bool written = std::fwrite(contents.data(), 1, contents.size(), file) == contents.size();
    written = std::fclose(file) == 0 && written;
    if (!written)
        std::remove(path.c_str());
    return written;
}

}  // namespace

int main(int argc, char **argv)
{
    std::optional<Options> options = ReadOptions(std::span(argv, static_cast<size_t>(argc)).subspan(argc > 0 ? 1 : 0));
    if (!options) {
        PrintUsage();
        return 2;
    }
    std::optional<std::vector<uint8_t>> input = ReadFile(options->input);
    if (!input) {
        std::fprintf(stderr, "adpcm_encoder: cannot read %s\n", options->input.c_str());
        return 1;
    }
    Sound sound;
    if (const char *reason = ReadSound(*input, &sound)) {
        std::fprintf(stderr, "adpcm_encoder: %s: %s\n", options->input.c_str(), reason);
        return 1;
    }

    size_t inputFrames = sound.samples.size() / sound.channels;
    size_t frames = inputFrames;
    adpcm_encoder::SoundEnd end = adpcm_encoder::SoundEnd::SILENCE;
    if (options->loop) {
        frames = adpcm_encoder::WholeBlockFrames(inputFrames);
        sound.samples = adpcm_encoder::ResampleLoop(sound.samples, sound.channels, frames);
        end = adpcm_encoder::SoundEnd::LOOP;
    }
    adpcm_encoder::EncodedSound encoded = adpcm_encoder::Encode(sound.samples, sound.channels, end);
    if (!WriteFile(options->output, MakeADPCMFile(sound, encoded.blocks))) {
        std::fprintf(stderr, "adpcm_encoder: cannot write %s\n", options->output.c_str());
        return 1;
    }

    std::printf("%s: %u Hz, %s, %zu samples, %zu KB, signal to noise %.1f dB", options->output.c_str(), sound.sampleRate,
                sound.channels == 1 ? "mono" : "stereo", frames, (encoded.blocks.size() + 1023) / 1024, encoded.signalToNoise);
    if (frames != inputFrames) {
        double cents = CENTS_PER_OCTAVE * std::log2(static_cast<double>(inputFrames) / static_cast<double>(frames));
        std::printf(", resampled from %zu samples (pitch %+.1f cents)", inputFrames, cents);
    }
    std::printf("\n");
    return 0;
}
