# Keylock scaler audio quality harness

`src/test/scalerqualitytest.cpp` (`ScalerQualityTest.*` in `mixxx-test`)
plays generated tracks through the real EngineMixer, EngineBuffer,
ReadAheadManager, CachingReader and keylock scaler, and records the deck
output after EnginePregain. Only the sound card is missing: callbacks run back
to back. The tests are skipped unless `MIXXX_SCALER_QUALITY_OUT` is set.

Signals (12 s, 44.1 kHz, 32-bit float): a 440 Hz sine at -6 dBFS, a click
track (1.5 ms 3 kHz bursts every 0.5 s), and programme material peaking at
0.95 (a sustained chord, with kick and hats from 6 s on).

Scenarios, for linear (keylock off), SoundTouch, Rubber Band R3 and Bungee,
at 256, 1024 and 4096 frame callbacks (5.8, 23 and 93 ms):

- `Steady`: tempo 0.6, 0.85, 1.0, 1.4, 1.5 and reverse; level, envelope
  modulation, pitch wobble, sine-fit SNR, clicks/discontinuities, dropouts,
  click timing against the reported play position, transient width and
  pre-echo, programme peaks, deck gain 0.8.
- `Transitions`: play start and stop, seek while playing, direction changes,
  tempo steps.
- `Loops`: loops of about 1 s, 250 ms and 62 ms whose end is 180 degrees out
  of phase with the start, an exact number of periods, and 0.33 period off.
- `LoopChanges`: a loop is disabled, moved, resized or enabled, or the deck
  is reversed, moved, scratched or changes tempo or pitch, 5, 30 and 60 ms
  before the loop end; also slip mode, a saved jump, repeat, and loops at the
  start and end of the track. Compare the raw recordings of two builds: with
  `MIXXX_SCALER_QUALITY_RAW=1`, `.pos.f64` holds the play position after each
  callback, which must not depend on how a loop is joined.
- `TrackLoops`: loops in other tracks, listed in the file
  `MIXXX_SCALER_QUALITY_LOOPS` as `name track.wav start-frame loop-frames
  tempo seconds`. Writes stereo recordings to listen to.
- `Timing`: processing time per callback (run it on its own).

## Running

```sh
# Bungee v2.4.15 as in the fork CI; prints the CMake arguments
tools/scaler_quality/build_bungee.sh <work-dir>
cmake -B build -DBUNGEE=ON -DBungee_INCLUDE_DIR=... -DBungee_LIBRARY=...
cmake --build build --target mixxx-test

MIXXX_SCALER_QUALITY_OUT=out/steady build/mixxx-test \
    --gtest_filter='ScalerQualityTest.Steady'
# likewise Transitions, Loops; Timing alone
python3 tools/scaler_quality/report.py out/steady out/transitions out/loops
```

`build_bungee.sh` applies `bungee-splice-grain.patch`. It adds a function to
Bungee that joins the end of a loop with its start, and Mixxx uses it if it is
there. Set `BUNGEE_UNPATCHED=1` to get the official sources, for a build that
crossfades loops before Bungee.

Optional environment: `MIXXX_SCALER_QUALITY_ENGINES=linear,bungee`,
`MIXXX_SCALER_QUALITY_FILTER=<substring of a run name>`,
`MIXXX_SCALER_QUALITY_RAW=1` to also write each run's left channel (`.f32`)
and the input tracks, and `MIXXX_SCALER_QUALITY_SAMPLERATE=48000` to run the
engine at another rate. The tracks stay at 44.1 kHz, so every scaler also
resamples, as it does for most users.

`loop_wraps.py out/loops` prints dip depth, dip duration and click energy at
each loop wrap from raw recordings. Use it to compare crossfades: the
`dip_db` values in the report are smoothed and understate short dips.

`bungee_reference.cpp` stretches the same input with Bungee outside Mixxx
and compares it with a raw harness recording, to tell Bungee behaviour from
wrapper behaviour.

`loop_jump_reference.cpp` plays a loop with the patched Bungee outside Mixxx,
joined by Bungee, by a crossfade, or by moving the position back. Compare it
with the `TrackLoops` recordings.
