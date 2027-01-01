// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Sound Effects: one-shot and looping sounds on a pool of APU voices (<xodk/audio/voice_pool.hpp>), from Xbox ADPCM files
// the build makes with the SDK's adpcm_encoder. Each sound is in memory twice, as ADPCM and as the 16-bit PCM it was made
// from, so that the two can be heard against each other; the screen shows what each takes. The voices decode ADPCM
// themselves and play both from ordinary heap memory.
//
// The pool plays eight sounds at once and stops the oldest one for a ninth (WhenPoolFull::STOP_OLDEST). Each sound is kept as
// a PoolSound handle, which stops being valid when its voice is stolen: that is how the title counts the steals, and how
// it knows to start a stolen loop again once a voice is free.
//
// The D-pad up and down picks a sound; A plays it from ADPCM, X from PCM (a looping one starts, changes over or stops); Y
// plays sixteen sounds in a row, more than the pool holds; B stops everything. Left and right set the pan, the triggers the
// gain, WHITE and BLACK the pitch: a playing loop follows at once, one-shots take them when they start. BACK ends the
// title.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <xodk.hpp>
#include <xodk/audio/voice_pool.hpp>

namespace apu = xodk::audio::apu;
namespace gamepad = xodk::input::gamepad;
namespace safe_save = xodk::runtime::files::safe_save;
namespace ui = xodk::ui;
using gamepad::Button;

namespace {

// --- The sounds

constexpr uint16_t WAV_FORMAT_PCM = 1;
constexpr uint16_t WAV_FORMAT_XBOX_ADPCM = 0x0069;
// An ADPCM block holds 64 samples of each channel in 36 bytes a channel.
constexpr uint32_t ADPCM_BLOCK_BYTES = 36;

// One encoding of a sound: the samples the voices read, on the heap, and what PlaySound takes. It stays where it is while
// voices play it.
struct Clip {
    std::vector<std::byte> samples;
    apu::Sound sound{};
};

struct Effect {
    const char *name;
    const char *file;
    bool looping;
    Clip adpcm;
    Clip pcm;
    float seconds = 0;
};

// The sounds the Makefile makes, in the screen's order.
std::array<Effect, 6> effects = {{
    {"Laser", "laser", false, {}, {}},
    {"Coin", "coin", false, {}, {}},
    {"Explosion", "explosion", false, {}, {}},
    {"Bell", "bell", false, {}, {}},
    {"Engine", "engine", true, {}, {}},
    {"Rain", "rain", true, {}, {}},
}};

template <typename Value>
Value Read(const std::byte *at)
{
    Value value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}

// A chunk of a WAV file: its data and size, or null when the file has no whole chunk called name.
struct Chunk {
    const std::byte *data = nullptr;
    uint32_t bytes = 0;
};

Chunk FindChunk(const std::vector<std::byte> &file, std::string_view name)
{
    constexpr size_t RIFF_HEADER_BYTES = 12;
    constexpr size_t CHUNK_HEADER_BYTES = 8;
    size_t position = RIFF_HEADER_BYTES;
    while (position + CHUNK_HEADER_BYTES <= file.size()) {
        const std::byte *header = file.data() + position;
        auto bytes = Read<uint32_t>(header + 4);
        position += CHUNK_HEADER_BYTES;
        if (bytes > file.size() - position)
            return Chunk{};
        if (std::memcmp(header, name.data(), 4) == 0)
            return Chunk{file.data() + position, bytes};
        position += bytes + bytes % 2;
    }
    return Chunk{};
}

// Loads a WAV file of 16-bit PCM or Xbox ADPCM into clip; the reason when it cannot, else empty.
std::string LoadClip(const std::string &path, Clip &clip)
{
    constexpr uint32_t FORMAT_BYTES = 16;
    std::vector<std::byte> file;
    safe_save::Result read = safe_save::ReadFileContents(path.c_str(), &file);
    if (read != safe_save::Result::SUCCESS)
        return path + ": " + safe_save::DescribeResult(read);
    Chunk format = FindChunk(file, "fmt ");
    Chunk samples = FindChunk(file, "data");
    if (format.bytes < FORMAT_BYTES || samples.bytes == 0)
        return path + ": not a WAV file";
    auto tag = Read<uint16_t>(format.data);
    auto channels = Read<uint16_t>(format.data + 2);
    auto bitsPerSample = Read<uint16_t>(format.data + 14);
    bool adpcm = tag == WAV_FORMAT_XBOX_ADPCM;
    if ((!adpcm && (tag != WAV_FORMAT_PCM || bitsPerSample != 16)) || channels < 1 || channels > 2)
        return path + ": neither 16-bit PCM nor Xbox ADPCM";
    uint32_t unitBytes = (adpcm ? ADPCM_BLOCK_BYTES : sizeof(int16_t)) * channels;
    if (samples.bytes % unitBytes != 0)
        return path + ": its last block is cut off";
    // A copy of the samples alone: the heap aligns it, and the file's headers are not kept.
    clip.samples.assign(samples.data, samples.data + samples.bytes);
    clip.sound.buffer = apu::Buffer{clip.samples.data(), samples.bytes};
    clip.sound.format = apu::Format{Read<uint32_t>(format.data + 4), static_cast<uint8_t>(channels), static_cast<uint8_t>(adpcm ? 0 : 2),
                                    adpcm ? apu::Codec::ADPCM : apu::Codec::PCM, apu::VoiceType::STATIC_2D};
    return {};
}

// Loads every sound in both encodings; the first failure's reason, else empty.
std::string LoadEffects()
{
    for (Effect &effect : effects) {
        for (Clip *clip : {&effect.adpcm, &effect.pcm}) {
            std::string folder = clip == &effect.adpcm ? "D:\\sounds\\adpcm\\" : "D:\\sounds\\pcm\\";
            std::string failure = LoadClip(folder + effect.file + ".wav", *clip);
            if (!failure.empty())
                return failure;
        }
        const apu::Format &format = effect.pcm.sound.format;
        effect.seconds = static_cast<float>(effect.pcm.sound.buffer.bytes) / static_cast<float>(format.channels * format.bytesPerSample * format.sampleRate);
        std::printf("sound_effects: %s: %lu bytes of PCM, %lu of ADPCM\n", effect.name, static_cast<unsigned long>(effect.pcm.sound.buffer.bytes),
                    static_cast<unsigned long>(effect.adpcm.sound.buffer.bytes));
    }
    return {};
}

// --- Playing them

constexpr uint32_t POOL_VOICES = 8;
constexpr float GAIN_STEP = 0.1f;
constexpr float PAN_STEP = 0.1f;
constexpr float PITCH_STEP = 0.05f;
constexpr float MIN_PITCH = 0.5f;
constexpr float MAX_PITCH = 2.0f;
constexpr int BURST_SOUNDS = 16;
constexpr float BURST_SECONDS_APART = 0.08f;

// A sound that plays: the pool's handle to it, and which effect it is.
struct PlayingSound {
    apu::PoolSound handle;
    size_t effect;
};

// A looping effect's state: the encoding it is to play from (none: it is off) and the pool's handle to it.
struct Loop {
    std::optional<apu::Codec> codec;
    apu::PoolSound handle;
};

struct Player {
    apu::VoicePool *pool = nullptr;
    std::vector<PlayingSound> playing;  // at most POOL_VOICES
    std::array<Loop, effects.size()> loops;
    float gain = 0.6f;
    float pan = 0;
    float pitch = 1;
    uint32_t played = 0;
    uint32_t stolen = 0;
    int burstLeft = 0;
    float nextBurstSound = 0;  // ui::GetTime when the burst's next sound plays
    std::minstd_rand randomness{1};
    std::array<char, 96> failure{};  // the last call that failed, for the screen
};

// Keeps a failed call's reason for the screen and the debug output; whether the call succeeded.
bool Check(Player &player, const char *what, apu::Result result)
{
    if (result == apu::Result::SUCCESS)
        return true;
    std::snprintf(player.failure.data(), player.failure.size(), "%s: %s", what, apu::DescribeResult(result));
    std::printf("sound_effects: %s\n", player.failure.data());
    return false;
}

// Takes the sounds that have ended off the list.
void DropEndedSounds(Player &player)
{
    std::erase_if(player.playing, [&player](const PlayingSound &sound) {
        const apu::Voice *voice = apu::GetPoolSoundVoice(player.pool, sound.handle);
        return voice == nullptr || apu::GetVoiceState(*voice) == apu::VoiceState::STOPPED;
    });
}

// Plays an effect from one of its encodings and returns the pool's handle to it (an empty one when it did not start). A handle that
// was good before the call and is not after it is the sound the pool stopped to make room.
apu::PoolSound Play(Player &player, size_t index, apu::Codec codec, const apu::PlayParameters &parameters)
{
    const Effect &effect = effects[index];
    DropEndedSounds(player);
    uint32_t voice = apu::NO_POOL_VOICE;
    const Clip &clip = codec == apu::Codec::ADPCM ? effect.adpcm : effect.pcm;
    if (!Check(player, effect.name, apu::PlaySound(player.pool, clip.sound, parameters, &voice)))
        return {};
    player.stolen += static_cast<uint32_t>(std::erase_if(player.playing, [&player](const PlayingSound &sound) {
        return apu::GetPoolSoundVoice(player.pool, sound.handle) == nullptr;
    }));
    player.played++;
    apu::PoolSound handle = apu::GetPoolSound(player.pool, voice);
    player.playing.push_back({handle, index});
    std::printf("sound_effects: %s from %s on voice %lu, gain %.2f, pan %.2f, pitch %.2f; %lu stolen\n", effect.name,
                codec == apu::Codec::ADPCM ? "ADPCM" : "PCM", static_cast<unsigned long>(voice), static_cast<double>(parameters.gain),
                static_cast<double>(parameters.pan), static_cast<double>(parameters.pitch), static_cast<unsigned long>(player.stolen));
    return handle;
}

void StartLoop(Player &player, size_t index)
{
    Loop &loop = player.loops[index];
    loop.handle = Play(player, index, *loop.codec, {.gain = player.gain, .pitch = player.pitch, .pan = player.pan, .looping = true});
    // A loop that cannot start is off, so that the same failure does not come back every frame.
    if (loop.handle.voice == apu::NO_POOL_VOICE)
        loop.codec.reset();
}

void StopLoop(Player &player, size_t index)
{
    Loop &loop = player.loops[index];
    apu::Voice *voice = apu::GetPoolSoundVoice(player.pool, loop.handle);
    if (voice != nullptr)
        Check(player, "StopVoice", apu::StopVoice(*voice));
    loop = {};
}

// A button for a one-shot plays it; for a loop it starts it, changes its encoding, or stops the one it started.
void PressPlay(Player &player, size_t index, apu::Codec codec)
{
    if (!effects[index].looping) {
        static_cast<void>(Play(player, index, codec, {.gain = player.gain, .pitch = player.pitch, .pan = player.pan}));
        return;
    }
    bool stopping = player.loops[index].codec == codec;
    StopLoop(player, index);
    if (stopping)
        return;
    player.loops[index].codec = codec;
    StartLoop(player, index);
}

void StopEverything(Player &player)
{
    player.burstLeft = 0;
    player.loops.fill({});
    apu::StopPoolVoices(player.pool);
}

// Gives the playing loops the gain, pan and pitch set now.
void UpdateLoops(Player &player)
{
    for (const Loop &loop : player.loops) {
        apu::Voice *voice = apu::GetPoolSoundVoice(player.pool, loop.handle);
        if (voice == nullptr)
            continue;
        Check(player, "SetMasterGain", apu::SetMasterGain(*voice, player.gain));
        Check(player, "SetPitch", apu::SetPitch(*voice, player.pitch));
        Check(player, "SetPoolSoundGainAndPan", apu::SetPoolSoundGainAndPan(player.pool, loop.handle, 1.0f, player.pan));
    }
}

// Plays the burst's next sound when it is due, each at a pan and pitch of its own and at half the gain, as many play together; and
// starts a stolen loop again once the pool has a voice for it.
void UpdatePlayer(Player &player)
{
    DropEndedSounds(player);
    if (player.burstLeft > 0) {
        if (ui::GetTime() < player.nextBurstSound)
            return;
        size_t index = 0;
        do {
            index = std::uniform_int_distribution<size_t>(0, effects.size() - 1)(player.randomness);
        } while (effects[index].looping);
        float pan = std::uniform_real_distribution<float>(-1.0f, 1.0f)(player.randomness);
        float pitch = std::uniform_real_distribution<float>(0.75f, 1.35f)(player.randomness);
        static_cast<void>(Play(player, index, apu::Codec::ADPCM, {.gain = 0.5f * player.gain, .pitch = pitch, .pan = pan}));
        player.nextBurstSound = ui::GetTime() + BURST_SECONDS_APART;
        player.burstLeft--;
        return;
    }
    for (size_t index = 0; index < player.loops.size(); index++) {
        const Loop &loop = player.loops[index];
        if (loop.codec && apu::GetPoolSoundVoice(player.pool, loop.handle) == nullptr && player.playing.size() < POOL_VOICES)
            StartLoop(player, index);
    }
}

// --- The screen

// The layout in logical units (ui::GetScreenArea).
constexpr float MARGIN = 24;
constexpr float ROW_HEIGHT = 20;
constexpr float LINE_HEIGHT = 18;
constexpr float CONTROL_COLUMN = 90;
constexpr float SLIDER_COLUMN = 180;
constexpr float SLIDER_WIDTH = 220;
// The right edge of each number column, as a part of the panel's width.
constexpr float LENGTH_COLUMN = 0.34f;
constexpr float PCM_COLUMN = 0.50f;
constexpr float ADPCM_COLUMN = 0.66f;
constexpr float SAVED_COLUMN = 0.81f;
constexpr float PLAYING_COLUMN = 0.97f;

// Text formatted into a fixed buffer: a steady frame allocates nothing.
struct Line {
    std::array<char, 96> text{};

    [[gnu::format(printf, 2, 3)]] explicit Line(const char *format, ...)
    {
        va_list values;
        va_start(values, format);
        std::vsnprintf(text.data(), text.size(), format, values);
        va_end(values);
    }
};

void DrawRightAligned(float right, float y, const char *text, ui::Colour colour)
{
    ui::DrawText(right - ui::MeasureText(text), y, text, colour);
}

double Kilobytes(uint32_t bytes)
{
    return static_cast<double>(bytes) / 1024.0;
}

// The numbers of a row: both sizes and the memory ADPCM saves.
void DrawSizes(const ui::Rect &row, float y, uint32_t pcmBytes, uint32_t adpcmBytes, ui::Colour colour)
{
    DrawRightAligned(row.x + PCM_COLUMN * row.w, y, Line("%.1f KB", Kilobytes(pcmBytes)).text.data(), colour);
    DrawRightAligned(row.x + ADPCM_COLUMN * row.w, y, Line("%.1f KB", Kilobytes(adpcmBytes)).text.data(), colour);
    DrawRightAligned(row.x + SAVED_COLUMN * row.w, y, Line("%.1f KB", Kilobytes(pcmBytes - adpcmBytes)).text.data(), colour);
}

// What the Playing column says: a loop's encoding, or how many voices play a one-shot.
Line DescribePlaying(const Player &player, size_t index)
{
    const Loop &loop = player.loops[index];
    if (loop.codec)
        return Line("%s", *loop.codec == apu::Codec::ADPCM ? "ADPCM" : "PCM");
    auto count = std::ranges::count(player.playing, index, &PlayingSound::effect);
    return count > 0 ? Line("%d", static_cast<int>(count)) : Line("-");
}

void DrawEffects(ui::Panel &panel, const Player &player, int picked, ui::ListState &list)
{
    const ui::Theme &theme = ui::GetTheme();
    panel.y += 4;
    ui::Rect heading{panel.x, panel.y, panel.width, ROW_HEIGHT};
    ui::DrawText(heading.x + 16, heading.y, "Sound", theme.dimText);
    DrawRightAligned(heading.x + LENGTH_COLUMN * heading.w, heading.y, "Length", theme.dimText);
    DrawRightAligned(heading.x + PCM_COLUMN * heading.w, heading.y, "PCM", theme.dimText);
    DrawRightAligned(heading.x + ADPCM_COLUMN * heading.w, heading.y, "ADPCM", theme.dimText);
    DrawRightAligned(heading.x + SAVED_COLUMN * heading.w, heading.y, "Saved", theme.dimText);
    DrawRightAligned(heading.x + PLAYING_COLUMN * heading.w, heading.y, "Playing", theme.dimText);
    panel.y += LINE_HEIGHT;

    constexpr int ROWS = static_cast<int>(effects.size());
    uint32_t pcmBytes = 0;
    uint32_t adpcmBytes = 0;
    ui::ListView view = ui::BeginList(ui::Rect{panel.x, panel.y, panel.width, ROW_HEIGHT * ROWS}, ROWS, ROW_HEIGHT, picked, list);
    for (int index = 0; index < ROWS; index++) {
        const Effect &effect = effects[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(view, index);
        ui::Colour colour = index == picked ? theme.accentPale : theme.text;
        float y = row.y + 6;
        ui::DrawText(row.x + 16, y, effect.name, colour);
        Line length("%.2f s%s", static_cast<double>(effect.seconds), effect.looping ? " loop" : "");
        DrawRightAligned(row.x + LENGTH_COLUMN * row.w, y, length.text.data(), colour);
        DrawSizes(row, y, effect.pcm.sound.buffer.bytes, effect.adpcm.sound.buffer.bytes, colour);
        DrawRightAligned(row.x + PLAYING_COLUMN * row.w, y, DescribePlaying(player, static_cast<size_t>(index)).text.data(), colour);
        pcmBytes += effect.pcm.sound.buffer.bytes;
        adpcmBytes += effect.adpcm.sound.buffer.bytes;
    }
    ui::EndList(view);
    panel.y += ROW_HEIGHT * ROWS;
    ui::DrawDivider(panel.x, panel.y, panel.width);
    panel.y += ui::DIVIDER_HEIGHT;
    ui::DrawText(panel.x + 16, panel.y, "All", theme.accentLight);
    DrawSizes(heading, panel.y, pcmBytes, adpcmBytes, theme.accentLight);
    Line saved("%lu %% saved", 100ul * (pcmBytes - adpcmBytes) / std::max(pcmBytes, 1u));
    DrawRightAligned(heading.x + PLAYING_COLUMN * heading.w, panel.y, saved.text.data(), theme.accentLight);
    panel.y += LINE_HEIGHT + 4;
}

// A setting's row: its name, the buttons that change it, its level and its value.
void DrawSetting(ui::Panel &panel, const char *name, const char *buttons, float fraction, const Line &value)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::DrawText(panel.x, panel.y + 2, name, theme.text);
    ui::DrawText(panel.x + CONTROL_COLUMN, panel.y + 2, buttons, theme.dimText);
    ui::DrawSlider(ui::Rect{panel.x + SLIDER_COLUMN, panel.y, SLIDER_WIDTH, 12}, fraction);
    ui::DrawText(panel.x + SLIDER_COLUMN + SLIDER_WIDTH + 16, panel.y + 2, value.text.data(), theme.text);
    panel.y += LINE_HEIGHT;
}

void DrawPool(ui::Panel &panel, const Player &player)
{
    const ui::Theme &theme = ui::GetTheme();
    size_t playing = player.playing.size();
    Line sounds("Sounds playing: %zu of %lu", playing, static_cast<unsigned long>(POOL_VOICES));
    ui::DrawText(panel.x, panel.y, sounds.text.data(), theme.text);
    ui::Rect meter{panel.x + SLIDER_COLUMN + 24, panel.y, SLIDER_WIDTH - 24, 8};
    ui::DrawProgressBar(meter, static_cast<float>(playing) / POOL_VOICES, playing == POOL_VOICES);
    panel.y += LINE_HEIGHT;
    // The spares are the voices a new sound starts on while the one stopped for it dies away.
    Line voices("Voices busy: %lu of %lu, spares included", static_cast<unsigned long>(apu::CountBusyPoolVoices(player.pool)),
                static_cast<unsigned long>(apu::GetPoolVoiceCount(player.pool)));
    ui::DrawText(panel.x, panel.y, voices.text.data(), theme.dimText);
    panel.y += LINE_HEIGHT;
    Line counts("Sounds played: %lu, stopped for a newer one: %lu", static_cast<unsigned long>(player.played), static_cast<unsigned long>(player.stolen));
    ui::DrawText(panel.x, panel.y, counts.text.data(), theme.dimText);
    panel.y += LINE_HEIGHT;
}

void Draw(const Player &player, int picked, ui::ListState &list)
{
    // Made once: a hint's label is a string.
    static const std::array<ui::Hint, 3> PLAY_HINTS = {{{ui::GamepadGlyph(Button::A), "PLAY ADPCM"},
                                                        {ui::GamepadGlyph(Button::X), "PLAY PCM"},
                                                        {ui::GamepadGlyph(Button::Y), "16 SOUNDS IN A ROW"}}};
    static const std::array<ui::Hint, 3> OTHER_HINTS = {{{ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "PICK"},
                                                         {ui::GamepadGlyph(Button::B), "STOP ALL"},
                                                         {ui::GamepadGlyph(Button::BACK), "END"}}};
    const ui::Theme &theme = ui::GetTheme();
    ui::Rect screen = ui::GetScreenArea();
    ui::BeginFrame();
    ui::DrawText(MARGIN, 18, "XODK sound effects", theme.accentPale, 2);

    ui::Panel panel = ui::DrawPanel(ui::Rect{MARGIN, 48, screen.w - 2 * MARGIN, 356});
    DrawEffects(panel, player, picked, list);
    ui::DrawPanelSection(panel, "Next sound and playing loops");
    DrawSetting(panel, "Pan", "left right", 0.5f + 0.5f * player.pan, Line("%.1f", static_cast<double>(player.pan + 0.0f)));
    DrawSetting(panel, "Gain", "triggers", player.gain, Line("%.1f", static_cast<double>(player.gain)));
    DrawSetting(panel, "Pitch", "WHITE BLACK", (player.pitch - MIN_PITCH) / (MAX_PITCH - MIN_PITCH), Line("%.2f", static_cast<double>(player.pitch)));
    panel.y += 4;
    ui::DrawPanelSection(panel, "Voice pool");
    DrawPool(panel, player);
    if (player.failure[0] != '\0')
        ui::DrawText(panel.x, panel.y, player.failure.data(), theme.error);

    ui::DrawHints(MARGIN, screen.h - 62, PLAY_HINTS);
    ui::DrawHints(MARGIN, screen.h - 34, OTHER_HINTS);
    ui::EndFrame();
}

// Shows why the title cannot go on in a notice (closed with A), and ends it.
int Fail(const char *what, const std::string &reason)
{
    std::printf("sound_effects: %s: %s\n", what, reason.c_str());
    ui::Dialog notice;
    notice.kind = ui::DialogKind::NOTICE;
    notice.title = what;
    notice.detail = reason;
    ui::Notify(notice);
    ui::Close();
    return 1;
}

// --- The controls

// Moves a setting one step, within low and high, and gives it to the playing loops. It is rounded to a whole number of steps, so
// that it comes back to 0 exactly.
void ChangeSetting(Player &player, float &setting, float step, float low, float high)
{
    setting = std::clamp(std::round(setting / step + 1.0f) * step, low, high);
    UpdateLoops(player);
}

// Acts on a press; false when it ends the title.
bool Press(Player &player, int &picked, const gamepad::ButtonEvent &event)
{
    constexpr int ROWS = static_cast<int>(effects.size());
    player.failure[0] = '\0';
    switch (ui::GetDirection(event.button)) {
    case ui::Direction::UP:
        picked = (picked + ROWS - 1) % ROWS;
        return true;
    case ui::Direction::DOWN:
        picked = (picked + 1) % ROWS;
        return true;
    case ui::Direction::LEFT:
        ChangeSetting(player, player.pan, -PAN_STEP, -1.0f, 1.0f);
        return true;
    case ui::Direction::RIGHT:
        ChangeSetting(player, player.pan, PAN_STEP, -1.0f, 1.0f);
        return true;
    default:
        break;
    }
    switch (event.button) {
    case Button::A:
        PressPlay(player, static_cast<size_t>(picked), apu::Codec::ADPCM);
        break;
    case Button::X:
        PressPlay(player, static_cast<size_t>(picked), apu::Codec::PCM);
        break;
    case Button::Y:
        player.burstLeft = BURST_SOUNDS;
        player.nextBurstSound = ui::GetTime();
        break;
    case Button::B:
        StopEverything(player);
        break;
    case Button::LEFT_TRIGGER:
        ChangeSetting(player, player.gain, -GAIN_STEP, 0.0f, 1.0f);
        break;
    case Button::RIGHT_TRIGGER:
        ChangeSetting(player, player.gain, GAIN_STEP, 0.0f, 1.0f);
        break;
    case Button::WHITE:
        ChangeSetting(player, player.pitch, -PITCH_STEP, MIN_PITCH, MAX_PITCH);
        break;
    case Button::BLACK:
        ChangeSetting(player, player.pitch, PITCH_STEP, MIN_PITCH, MAX_PITCH);
        break;
    case Button::BACK:
        return false;
    default:
        break;
    }
    return true;
}

}  // namespace

int main()
{
    // The debug output says why when the screen cannot open.
    if (!ui::Open())
        return 1;
    std::string failure = LoadEffects();
    if (!failure.empty())
        return Fail("No sounds", failure);
    apu::Result result = apu::Initialize();
    if (result != apu::Result::SUCCESS)
        return Fail("No audio", apu::DescribeResult(result));
    Player player;
    player.playing.reserve(POOL_VOICES);
    player.pool = apu::CreateVoicePool(POOL_VOICES, apu::WhenPoolFull::STOP_OLDEST, &result);
    if (player.pool == nullptr) {
        apu::Shutdown();
        return Fail("No voices", apu::DescribeResult(result));
    }
    std::printf("sound_effects: ready\n");

    ui::ListState list;
    int picked = 0;
    bool running = true;
    while (running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed && !Press(player, picked, event))
                running = false;
        }
        UpdatePlayer(player);
        Draw(player, picked, list);
    }
    apu::DestroyVoicePool(player.pool);
    apu::Shutdown();
    ui::Close();
    return 0;
}
