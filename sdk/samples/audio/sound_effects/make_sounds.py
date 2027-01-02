# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

"""Synthesises one of the sample's sounds into a WAV file: 16-bit PCM, mono, 22 050 Hz, its peak at -1 dBFS.

    python3 make_sounds.py NAME OUTPUT.wav

NAME is laser, coin, explosion, bell (played once), engine or rain (loops: the last sample runs on into the first). The
same name always gives the same file."""

import array
import math
import pathlib
import random
import sys
import wave

SAMPLE_RATE = 22050
PEAK = 32767 * 10 ** (-1 / 20)
# A one-shot sound fades out over its last milliseconds, so that it ends without a click.
FADE_SECONDS = 0.01
TURN = 2 * math.pi


def synthesise(seconds, sample_at):
    """A one-shot sound from its value at each time in seconds, faded out at its end."""
    count = round(seconds * SAMPLE_RATE)
    fade = FADE_SECONDS * SAMPLE_RATE
    return [sample_at(index / SAMPLE_RATE) * min(1.0, (count - index) / fade) for index in range(count)]


def laser():
    # A square wave falling from 2000 Hz to 200 Hz; the phase is the integral of the frequency.
    def sample_at(time):
        phase = 200 * time + 1800 * (1 - math.exp(-9 * time)) / 9
        return (1.0 if phase % 1 < 0.5 else -1.0) * (1 - time / 0.35)

    return synthesise(0.35, sample_at)


def coin():
    # Two notes, the second one rung out.
    def sample_at(time):
        frequency = 988 if time < 0.08 else 1319
        return math.sin(TURN * frequency * time) * math.exp(-6 * time)

    return synthesise(0.45, sample_at)


def explosion():
    # Noise through a low-pass filter that closes as the sound decays.
    noise = random.Random(1)
    smoothed = 0.0

    def sample_at(time):
        nonlocal smoothed
        smoothed += (noise.uniform(-1, 1) - smoothed) * (0.05 + 0.3 * math.exp(-4 * time))
        return smoothed * math.exp(-3 * time)

    return synthesise(1.5, sample_at)


def bell():
    # A bell's partials, the higher ones dying away sooner.
    partials = ((660, 1.0, 2.5), (1650, 0.5, 4.0), (2970, 0.25, 6.0))

    def sample_at(time):
        return sum(level * math.sin(TURN * frequency * time) * math.exp(-decay * time) for frequency, level, decay in partials)

    return synthesise(1.6, sample_at)


def engine():
    # Harmonics of 55 Hz swelling eleven times a second: every part has a whole number of cycles in the second it lasts.
    def sample_at(time):
        tone = sum(math.sin(TURN * 55 * harmonic * time + harmonic * harmonic) / harmonic for harmonic in range(1, 13))
        return tone * (1 + 0.35 * math.sin(TURN * 11 * time))

    return [sample_at(index / SAMPLE_RATE) for index in range(SAMPLE_RATE)]


def rain():
    # Noise with its low frequencies taken out. The filter runs through the noise twice and the second pass is kept: it
    # starts in the state the sound ends in, so the loop point cannot be heard.
    source = random.Random(2)
    noise = [source.uniform(-1, 1) for _ in range(2 * SAMPLE_RATE)]
    low = 0.0
    smoothed = 0.0
    samples = []
    for value in noise + noise:
        low += (value - low) * 0.05
        smoothed += (value - low - smoothed) * 0.5
        samples.append(smoothed)
    return samples[len(noise):]


SOUNDS = {"laser": laser, "coin": coin, "explosion": explosion, "bell": bell, "engine": engine, "rain": rain}


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in SOUNDS:
        sys.exit(f"usage: make_sounds.py {{{','.join(SOUNDS)}}} OUTPUT.wav")
    samples = SOUNDS[sys.argv[1]]()
    scale = PEAK / max(abs(sample) for sample in samples)
    values = array.array("h", (round(sample * scale) for sample in samples))
    if sys.byteorder == "big":
        values.byteswap()
    output = pathlib.Path(sys.argv[2])
    with wave.open(str(output), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(SAMPLE_RATE)
        file.writeframes(values.tobytes())


if __name__ == "__main__":
    main()
