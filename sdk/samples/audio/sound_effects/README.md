sound_effects
=============

![screenshot](screenshot.png)

One-shot and looping sound effects on a pool of APU voices (`<xodk/audio/voice_pool.hpp>`), stored as Xbox ADPCM: 84 KB
for the six sounds in place of 297 KB of PCM, decoded by the voices at no CPU cost.
- **Encoding in the build:** the Makefile runs `bin/adpcm_encoder` on each WAV file, with `--loop` for the looping ones so
  that no silence is added at the loop point. Copy its rules into your title's Makefile.
- **Loading:** the title reads the `fmt ` and `data` chunks itself (SDL's WAV loader does not take Xbox ADPCM). Static
  voices play from ordinary heap memory; only streams need contiguous memory.
- **ADPCM against PCM:** each sound is also loaded as the PCM it was made from, so that A and X play the same sound from
  both. A title ships the ADPCM files only.
- **Voice stealing:** the pool plays eight sounds at once (`CreateVoicePool` with `WhenPoolFull::STOP_OLDEST`) and stops the
  oldest one for a ninth, on one of its four spare voices.
- **Handles:** a `PoolSound` is no longer valid once its voice is stolen. The title counts the steals that way, and starts
  a stolen loop again when a voice is free. A loop that must never stop belongs in a pool of its own.
- **Gain, pan and pitch:** set when a sound starts (`PlayParameters`), and on a playing loop with `SetMasterGain`,
  `SetPoolSoundGainAndPan` and `SetPitch`.

**Controls:** the D-pad up and down picks a sound; A plays it from ADPCM, X from PCM (the same button again stops a loop); Y
plays 16 sounds in a row, more than the pool holds; B stops everything. Left and right set the pan, the triggers the gain,
WHITE and BLACK the pitch. BACK ends the title.

The sounds are original: `make_sounds.py` synthesises them during the build (Python 3, no other packages), so there are no
sound files in the folder.

Written for XODK.
