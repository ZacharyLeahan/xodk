// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox ADPCM voices play their whole buffer: the voice processor counts a buffer's offsets in samples for ADPCM as for
// PCM (an ADPCM block of 36 bytes a channel is 64 samples), so a static buffer of one second played once stops after
// one second, mono and stereo, as the same second of PCM does; a looped one goes through all its samples; and a
// stream's buffer of more than 65535 samples (several segments) plays to its end (its callback runs after its whole
// length). What the voices decode is read back from the APU's output buffer: a block plays its header's sample and 63
// of its codes, a sound from the SDK's encoder (tools/adpcm_encoder) plays as its decoded samples do in PCM, and so does
// one in heap memory with a block that crosses into a page elsewhere in physical memory. Each check prints
// "apu_adpcm: PASS ..." or "apu_adpcm: FAIL ..." to the debug output; INFO lines show what SetPlaybackOffset does.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <thread>
#include <vector>
#include <xodk.hpp>
#include <xodk/console/kernel.h>

#include "test_status.hpp"
#include "xbox_adpcm.h"

namespace apu = xodk::audio::apu;
namespace memory = xodk::runtime::memory;
namespace status = tests::status;

namespace {

int passes = 0;
int failures = 0;

constexpr uint32_t SAMPLE_RATE = 48000;
constexpr uint32_t ADPCM_BLOCK_BYTES = 36;  // a channel's
constexpr uint32_t ADPCM_SAMPLES_PER_BLOCK = 64;
// One second of ADPCM.
constexpr uint32_t SECOND_BLOCKS = SAMPLE_RATE / ADPCM_SAMPLES_PER_BLOCK;
// A stream buffer of 2000 blocks: 128000 samples, more than one segment's 65535.
constexpr uint32_t STREAM_BLOCKS = 2000;

void Report(bool passed, const char *check, const char *detail)
{
    (passed ? passes : failures)++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "apu_adpcm: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

double MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// Zeroed Xbox ADPCM blocks (predictor 0, step index 0, codes 0: silence) in contiguous memory, or null.
void *SilentAdpcm(uint32_t blocks, uint32_t channels)
{
    uint32_t bytes = blocks * ADPCM_BLOCK_BYTES * channels;
    void *data = memory::AllocateContiguous(bytes);
    if (data != nullptr)
        std::memset(data, 0, bytes);
    return data;
}

// Starts the voice and waits (up to timeoutMilliseconds) for it to stop; the milliseconds it played, or -1 when it was
// still playing at the timeout or did not start.
double PlayUntilStopped(apu::Voice &voice, double timeoutMilliseconds)
{
    auto start = std::chrono::steady_clock::now();
    if (apu::StartVoice(voice) != apu::Result::SUCCESS)
        return -1.0;
    while (apu::GetVoiceState(voice) != apu::VoiceState::STOPPED) {
        if (MillisecondsSince(start) > timeoutMilliseconds) {
            static_cast<void>(apu::StopVoice(voice));
            return -1.0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return MillisecondsSince(start);
}

// A static voice playing buffer once: how long it played against the expected milliseconds (within 5 %).
void CheckOneShot(const char *check, const apu::Format &format, const apu::Buffer &buffer, double expectedMilliseconds)
{
    apu::Voice voice;
    char detail[160];
    if (apu::CreateVoice(voice, format) != apu::Result::SUCCESS || apu::SubmitBuffer(voice, buffer) != apu::Result::SUCCESS) {
        Report(false, check, "CreateVoice or SubmitBuffer failed");
        return;
    }
    double played = PlayUntilStopped(voice, expectedMilliseconds * 2.0 + 500.0);
    apu::DestroyVoice(voice);
    std::snprintf(detail, sizeof(detail), "(played %.0f ms, expected %.0f ms)", played, expectedMilliseconds);
    Report(played > expectedMilliseconds * 0.95 && played < expectedMilliseconds * 1.05, check, detail);
}

void TestOneShots()
{
    // PCM first, as the reference the ADPCM voices must match.
    void *pcm = memory::AllocateContiguous(SAMPLE_RATE * 2);
    void *mono = SilentAdpcm(SECOND_BLOCKS, 1);
    void *stereo = SilentAdpcm(SECOND_BLOCKS, 2);
    if (pcm == nullptr || mono == nullptr || stereo == nullptr) {
        Report(false, "one-shot buffers", "AllocateContiguous failed");
        return;
    }
    std::memset(pcm, 0, SAMPLE_RATE * 2);
    CheckOneShot("PCM one second played once", {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}, {pcm, SAMPLE_RATE * 2}, 1000.0);
    CheckOneShot("ADPCM mono one second played once", {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D},
                 {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}, 1000.0);
    CheckOneShot("ADPCM stereo one second played once", {SAMPLE_RATE, 2, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D},
                 {stereo, SECOND_BLOCKS * ADPCM_BLOCK_BYTES * 2}, 1000.0);
    // SetPlaybackOffset, set while the voice plays (block 375 of 750, half a second) and while it is stopped: on a 1.6 the
    // voice plays on from the start either way, PCM as ADPCM, so these are INFO lines, not checks.
    apu::Voice voice;
    if (apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(voice, {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}) == apu::Result::SUCCESS && apu::StartVoice(voice) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        apu::Result set = apu::SetPlaybackOffset(voice, SECOND_BLOCKS / 2 * ADPCM_BLOCK_BYTES);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        uint32_t position = apu::GetPlaybackOffset(voice);
        while (apu::GetVoiceState(voice) != apu::VoiceState::STOPPED && MillisecondsSince(start) < 1500.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        double played = MillisecondsSince(start);
        apu::DestroyVoice(voice);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO ADPCM offset of half a second set while playing: %s, position %lu 20 ms later, played %.0f ms\n",
                       apu::DescribeResult(set), static_cast<unsigned long>(position), played);
    }
    apu::Voice stopped;
    if (apu::CreateVoice(stopped, {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(stopped, {pcm, SAMPLE_RATE * 2}) == apu::Result::SUCCESS) {
        apu::Result set = apu::SetPlaybackOffset(stopped, SAMPLE_RATE);
        double played = PlayUntilStopped(stopped, 2500.0);
        apu::DestroyVoice(stopped);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO PCM offset of half a second set while stopped: %s, then played %.0f ms\n",
                       apu::DescribeResult(set), played);
    }
    apu::Voice playing;
    if (apu::CreateVoice(playing, {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(playing, {pcm, SAMPLE_RATE * 2}) == apu::Result::SUCCESS && apu::StartVoice(playing) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        apu::Result set = apu::SetPlaybackOffset(playing, SAMPLE_RATE);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        uint32_t position = apu::GetPlaybackOffset(playing);
        while (apu::GetVoiceState(playing) != apu::VoiceState::STOPPED && MillisecondsSince(start) < 1500.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        double played = MillisecondsSince(start);
        apu::DestroyVoice(playing);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO PCM offset of half a second set while playing: %s, position %lu 20 ms later, played %.0f ms\n",
                       apu::DescribeResult(set), static_cast<unsigned long>(position), played);
    }
    memory::FreeContiguous(pcm);
    memory::FreeContiguous(mono);
    memory::FreeContiguous(stereo);
}

void TestLoop()
{
    void *mono = SilentAdpcm(SECOND_BLOCKS, 1);
    apu::Voice voice;
    char detail[160];
    if (mono == nullptr || apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}) != apu::Result::SUCCESS
        || apu::SubmitBuffer(voice, {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}) != apu::Result::SUCCESS
        || apu::SetLooping(voice, true) != apu::Result::SUCCESS || apu::StartVoice(voice) != apu::Result::SUCCESS) {
        Report(false, "ADPCM loop", "the voice did not start");
        memory::FreeContiguous(mono);
        return;
    }
    // 1.5 s: the position goes up to the last sample, wraps to the start and keeps playing.
    // The first read waits for the voice processor to have taken the voice (before, it shows the last voice's position).
    auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    uint32_t previous = apu::GetPlaybackOffset(voice);
    uint32_t highest = previous;
    uint32_t wraps = 0;
    while (MillisecondsSince(start) < 1500.0) {
        uint32_t position = apu::GetPlaybackOffset(voice);
        if (position > highest)
            highest = position;
        if (position < previous)
            wraps++;
        previous = position;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    bool playing = apu::GetVoiceState(voice) == apu::VoiceState::PLAYING;
    apu::DestroyVoice(voice);
    memory::FreeContiguous(mono);
    uint32_t lastSample = SECOND_BLOCKS * ADPCM_SAMPLES_PER_BLOCK - 1;
    std::snprintf(detail, sizeof(detail), "(highest position %lu of %lu, %lu wraps in 1.5 s, %s)", static_cast<unsigned long>(highest),
                  static_cast<unsigned long>(lastSample), static_cast<unsigned long>(wraps), playing ? "playing" : "stopped");
    Report(highest > lastSample - SAMPLE_RATE / 20 && highest <= lastSample && wraps == 1 && playing, "ADPCM loop", detail);
}

std::atomic<int> streamBuffersPlayed = 0;

void CountPlayedBuffer(apu::Voice *, void *)
{
    streamBuffersPlayed++;
}

void TestStream()
{
    void *stream = SilentAdpcm(STREAM_BLOCKS, 1);
    apu::Voice voice;
    char detail[160];
    static apu::Buffer buffer{};
    buffer = {stream, STREAM_BLOCKS * ADPCM_BLOCK_BYTES};
    if (stream == nullptr || apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STREAM_2D}) != apu::Result::SUCCESS) {
        Report(false, "ADPCM stream buffer of 128000 samples", "CreateVoice failed");
        memory::FreeContiguous(stream);
        return;
    }
    // A stream keeps playing (silence) after its last buffer: the buffer has played when its callback runs.
    apu::SetBufferCallback(voice, CountPlayedBuffer, nullptr);
    double played = -1.0;
    if (apu::QueueBuffer(voice, buffer) == apu::Result::SUCCESS && apu::StartVoice(voice) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        while (streamBuffersPlayed == 0 && MillisecondsSince(start) < 6000.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (streamBuffersPlayed > 0)
            played = MillisecondsSince(start);
    }
    apu::DestroyVoice(voice);
    memory::FreeContiguous(stream);
    double expected = STREAM_BLOCKS * ADPCM_SAMPLES_PER_BLOCK * 1000.0 / SAMPLE_RATE;
    std::snprintf(detail, sizeof(detail), "(played %.0f ms, expected %.0f ms; %d buffer callbacks)", played, expected, streamBuffersPlayed.load());
    Report(played > expected * 0.95 && played < expected * 1.05 && streamBuffersPlayed == 1, "ADPCM stream buffer of 128000 samples", detail);
}

// --- What the voices decode

// The bus master's PCM output (AC97 2.1): the address of its list of buffers, whose first entry starts with the address
// of the buffer the APU's DSP writes the mix into, 16-bit stereo at 48 kHz.
constexpr uintptr_t PCM_OUTPUT_DESCRIPTORS = 0xFEC00110;
constexpr uintptr_t CONTIGUOUS_MAPPING = 0x80000000;
constexpr size_t OUTPUT_FRAMES = 0x2000 / 4;
// The level a voice on both front channels comes out at is measured, not assumed; this is what counts as sound.
constexpr int SILENCE_LEVEL = 8;

// The left channel of the mix while the voice plays data (looping), one output buffer of it, or empty when the voice did
// not start. The copy holds one joint where the DSP was writing.
std::vector<int> RecordVoice(const apu::Format &format, const void *data, uint32_t bytes)
{
    apu::Voice voice;
    if (apu::CreateVoice(voice, format) != apu::Result::SUCCESS || apu::SubmitBuffer(voice, {data, bytes}) != apu::Result::SUCCESS
        || apu::SetMasterGain(voice, 1.0f) != apu::Result::SUCCESS || apu::SetLooping(voice, true) != apu::Result::SUCCESS
        || apu::StartVoice(voice) != apu::Result::SUCCESS)
        return {};
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    uint32_t descriptors = *reinterpret_cast<volatile uint32_t *>(PCM_OUTPUT_DESCRIPTORS);
    uint32_t output = *reinterpret_cast<volatile uint32_t *>(CONTIGUOUS_MAPPING | descriptors);
    const auto *frames = reinterpret_cast<volatile int16_t *>(CONTIGUOUS_MAPPING | output);
    std::vector<int> left(OUTPUT_FRAMES);
    for (size_t frame = 0; frame < OUTPUT_FRAMES; frame++)
        left[frame] = frames[frame * 2];
    static_cast<void>(apu::StopVoiceAndWait(voice));
    apu::DestroyVoice(voice);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return left;
}

// Whether a recording shows sound. It never does in xemu unless its "Use DSP" setting is on: the DSP writes the mix.
bool TestOutputBuffer()
{
    constexpr uint32_t FRAMES = 512;
    auto *pcm = static_cast<int16_t *>(memory::AllocateContiguous(FRAMES * 2));
    if (pcm == nullptr)
        return false;
    std::fill_n(pcm, FRAMES, static_cast<int16_t>(8000));
    std::vector<int> played = RecordVoice({SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}, pcm, FRAMES * 2);
    memory::FreeContiguous(pcm);
    if (!played.empty() && *std::ranges::max_element(played) > SILENCE_LEVEL)
        return true;
    status::Report(status::Verdict::SKIP, "apu_adpcm: SKIP what the voices decode: the output buffer is silent (xemu needs its Use DSP setting)\n");
    return false;
}

// Blocks that hold 8000 and rise in their last four codes only, by 11, 30, 63 and 135: the highest sample tells whether
// the 64th code (the last 135) is played. The voice's filter rounds a peak of one sample off, so the nearer height counts.
void TestBlockLength()
{
    constexpr int LEVEL = 8000;
    constexpr int RISE_OF_63_CODES = 11 + 30 + 63;
    constexpr int RISE_OF_64_CODES = RISE_OF_63_CODES + 135;
    constexpr uint32_t BLOCKS = 64;
    auto *data = static_cast<uint8_t *>(SilentAdpcm(BLOCKS, 1));
    char detail[160] = "(no memory or no voice)";
    bool sixtyThree = false;
    if (data != nullptr) {
        for (uint32_t block = 0; block < BLOCKS; block++) {
            uint8_t *bytes = data + block * ADPCM_BLOCK_BYTES;
            bytes[0] = LEVEL & 0xFF;
            bytes[1] = LEVEL >> 8;
            bytes[ADPCM_BLOCK_BYTES - 2] = 0x77;
            bytes[ADPCM_BLOCK_BYTES - 1] = 0x77;
        }
        std::vector<int> played = RecordVoice({SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}, data, BLOCKS * ADPCM_BLOCK_BYTES);
        if (!played.empty()) {
            std::vector<int> sorted = played;
            std::ranges::sort(sorted);
            int level = sorted[sorted.size() / 2];
            double rise = level > SILENCE_LEVEL ? static_cast<double>(sorted.back() - level) * LEVEL / level : 0.0;
            sixtyThree = rise > RISE_OF_63_CODES / 2.0 && rise < (RISE_OF_63_CODES + RISE_OF_64_CODES) / 2.0;
            std::snprintf(detail, sizeof(detail), "(level %d, rise %.0f of the sound's; 63 codes give %d, 64 give %d)", level, rise, RISE_OF_63_CODES,
                          RISE_OF_64_CODES);
        }
    }
    Report(sixtyThree, "ADPCM block plays its header's sample and 63 codes", detail);
    memory::FreeContiguous(data);
}

// How far the played samples are from a cycle of sound at the best offset and level, in dB below the sound. The joint in
// the recording is left out by comparing the first and second half on their own and taking the better.
double DistanceBelow(const std::vector<int> &played, const std::vector<int16_t> &sound)
{
    double best = 0.0;
    size_t half = played.size() / 2;
    for (size_t start = 0; start < played.size(); start += half) {
        for (size_t offset = 0; offset < sound.size(); offset++) {
            double playedSound = 0.0;
            double soundSound = 0.0;
            double playedPlayed = 0.0;
            for (size_t frame = 0; frame < half; frame++) {
                double sample = sound[(offset + frame) % sound.size()];
                double heard = played[start + frame];
                playedSound += heard * sample;
                soundSound += sample * sample;
                playedPlayed += heard * heard;
            }
            double difference = playedPlayed - playedSound * playedSound / soundSound;
            if (playedSound > 0.0 && playedPlayed > 0.0)
                best = std::max(best, 10.0 * std::log10(playedPlayed / std::max(difference, 1.0)));
        }
    }
    return best;
}

// One loop of 512 samples, a tone of 3 cycles and one of 17, from the encoder and in PCM.
void TestEncodedSound()
{
    constexpr size_t FRAMES = 512;
    std::vector<int16_t> sound(FRAMES);
    for (size_t frame = 0; frame < FRAMES; frame++) {
        double turn = 2.0 * std::numbers::pi * static_cast<double>(frame) / FRAMES;
        sound[frame] = static_cast<int16_t>(9000.0 * std::sin(3.0 * turn) + 3000.0 * std::sin(17.0 * turn));
    }
    adpcm_encoder::EncodedSound encoded = adpcm_encoder::Encode(sound, 1, adpcm_encoder::SoundEnd::LOOP);
    void *pcm = memory::AllocateContiguous(FRAMES * 2);
    void *adpcm = memory::AllocateContiguous(encoded.blocks.size());
    char detail[160] = "(no memory or no voice)";
    bool matches = false;
    if (pcm != nullptr && adpcm != nullptr) {
        std::memcpy(pcm, sound.data(), FRAMES * 2);
        std::memcpy(adpcm, encoded.blocks.data(), encoded.blocks.size());
        std::vector<int> playedPCM = RecordVoice({SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}, pcm, FRAMES * 2);
        std::vector<int> playedADPCM =
            RecordVoice({SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}, adpcm, static_cast<uint32_t>(encoded.blocks.size()));
        if (!playedPCM.empty() && !playedADPCM.empty()) {
            double pcmDistance = DistanceBelow(playedPCM, sound);
            double adpcmDistance = DistanceBelow(playedADPCM, sound);
            matches = pcmDistance > 40.0 && adpcmDistance > encoded.signalToNoise - 2.0;
            std::snprintf(detail, sizeof(detail), "(noise below the sound: %.1f dB, the encoder said %.1f dB; PCM %.1f dB)", adpcmDistance,
                          encoded.signalToNoise, pcmDistance);
        }
    }
    Report(matches, "ADPCM from the encoder plays as the sound it was made from", detail);
    memory::FreeContiguous(pcm);
    memory::FreeContiguous(adpcm);
}

constexpr uint32_t PAGE_BYTES = 4096;

// Heap memory with a page boundary whose two pages are not neighbours in physical memory: the allocations made to find
// it (kept until the end, so that each is another place) and the boundary's address, or null.
struct SplitPages
{
    std::vector<std::vector<uint8_t>> allocations;
    uint8_t *boundary = nullptr;
};

SplitPages FindSplitPages()
{
    constexpr int ATTEMPTS = 64;
    SplitPages split;
    for (int attempt = 0; attempt < ATTEMPTS && split.boundary == nullptr; attempt++) {
        std::vector<uint8_t> &memory = split.allocations.emplace_back(PAGE_BYTES * 8);
        uintptr_t first = (reinterpret_cast<uintptr_t>(memory.data()) + PAGE_BYTES - 1) & ~static_cast<uintptr_t>(PAGE_BYTES - 1);
        for (uintptr_t page = first; page + 2 * PAGE_BYTES <= reinterpret_cast<uintptr_t>(memory.data()) + memory.size(); page += PAGE_BYTES) {
            auto *second = reinterpret_cast<uint8_t *>(page + PAGE_BYTES);
            if (MmGetPhysicalAddress(second) != MmGetPhysicalAddress(reinterpret_cast<void *>(page)) + PAGE_BYTES) {
                split.boundary = second;
                break;
            }
        }
    }
    return split;
}

// The encoded loop, mono and stereo, across a boundary between two pages that are apart in physical memory, with the
// boundary at every place in a block where a buffer aligned to 4 bytes can have it.
void TestSplitPages()
{
    constexpr size_t FRAMES = 512;
    constexpr uint32_t BLOCKS_BEFORE = 4;
    SplitPages split = FindSplitPages();
    if (split.boundary == nullptr) {
        status::Report(status::Verdict::SKIP, "apu_adpcm: SKIP ADPCM across split pages: the heap's pages are all neighbours\n");
        return;
    }
    std::vector<int16_t> sound(FRAMES);
    for (size_t frame = 0; frame < FRAMES; frame++) {
        double turn = 2.0 * std::numbers::pi * static_cast<double>(frame) / FRAMES;
        sound[frame] = static_cast<int16_t>(9000.0 * std::sin(3.0 * turn) + 3000.0 * std::sin(17.0 * turn));
    }
    for (uint8_t channels = 1; channels <= 2; channels++) {
        std::vector<int16_t> samples;
        for (int16_t sample : sound)
            samples.insert(samples.end(), channels, sample);
        adpcm_encoder::EncodedSound encoded = adpcm_encoder::Encode(samples, channels, adpcm_encoder::SoundEnd::LOOP);
        uint32_t blockBytes = ADPCM_BLOCK_BYTES * channels;
        double worst = 1000.0;
        uint32_t worstPlace = 0;
        for (uint32_t place = 0; place < blockBytes; place += 4) {
            uint8_t *start = split.boundary - BLOCKS_BEFORE * blockBytes - place;
            std::memcpy(start, encoded.blocks.data(), encoded.blocks.size());
            std::vector<int> played = RecordVoice({SAMPLE_RATE, channels, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}, start,
                                                  static_cast<uint32_t>(encoded.blocks.size()));
            double distance = played.empty() ? 0.0 : DistanceBelow(played, sound);
            if (distance < worst) {
                worst = distance;
                worstPlace = place;
            }
        }
        char detail[160];
        std::snprintf(detail, sizeof(detail), "(%s, worst noise %.1f dB below the sound with the page ending %lu bytes into a block, the encoder said %.1f dB)",
                      channels == 1 ? "mono" : "stereo", worst, static_cast<unsigned long>(worstPlace), encoded.signalToNoise);
        Report(worst > encoded.signalToNoise - 2.0, "ADPCM across pages apart in physical memory", detail);
    }
}

}  // namespace

int main()
{
    status::Start("apu_adpcm", 4);
    if (apu::Initialize() != apu::Result::SUCCESS) {
        Report(false, "Initialize", "the APU did not start");
    } else {
        status::Begin("one-shots");
        TestOneShots();
        status::Begin("loop");
        TestLoop();
        status::Begin("stream");
        TestStream();
        status::Begin("decoding");
        if (TestOutputBuffer()) {
            TestBlockLength();
            TestEncodedSound();
            TestSplitPages();
        }
        apu::Shutdown();
    }
    std::printf("apu_adpcm: done, %d passed, %d failed\n", passes, failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
