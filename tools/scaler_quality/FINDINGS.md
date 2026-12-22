# Findings, December 2026

Measured with this harness on `test/scaler-audio-quality` (Bungee v2.4.15).
Signalsmith was measured from PR 15902 at ca2d43712e, ported onto a local
branch only for this comparison. The engine ran at 44.1 kHz and at 48 kHz,
with 44.1 kHz tracks in both cases. Callbacks were 256, 1024 and 4096
frames.

## Bungee

- Steady playback at tempo 0.6 to 1.5, forward and reverse:
  - level within 0.07 dB of linear;
  - amplitude wobble at most 0.11 dB (0.2 to 0.3 % at 86 Hz, the grain
    rate);
  - pitch wobble under 0.7 cents;
  - sine SNR 45 to 55 dB;
  - no dropouts;
  - clicks land within 0.03 ms of the reported play position, at their
    source width, with pre-echo below -70 dB.
- The "tremolo-like warping at -15 %" reported on PR 16435 did not show on
  a sine or a sustained chord. The chord's envelope modulation is the same
  as with Rubber Band and SoundTouch.
- Programme peaks can rise by up to about 1 dB at tempo 0.85 to 1.5. The
  standalone `bungee_reference` gives the same peaks without Mixxx. At tempo
  1.0 the Mixxx output is bit-identical to the reference. So the extra peak
  comes from Bungee itself, not from our wrapper.
- Start, stop, seek, direction change and tempo steps behave like linear.
  No bent fade-in, no rise-sag-rise after a seek.
- A 48 kHz engine changes every Bungee figure by at most 0.3 dB.
- Processing time per 5.8 ms callback: mean 0.16 to 0.22 ms, worst 2.1 to
  3.5 ms. Per 23 ms callback: mean 0.6 to 0.95 ms, worst 2.3 to 8 ms.
  Measured on a desktop under normal load, recorded only.

No defect was found in our Bungee scaler, so no fix was made.

## Shared engine code (all engines, linear included)

- Loop wrap: a loop whose end is out of phase with its start dips at the
  wrap with every engine. ReadAheadManager crossfades the wrap over one read.
  Linear reads one callback, so its dip grows with callback size, from -3 dB
  at 256 frames to -27 dB at 4096. Bungee reads whole grains, so its dip is
  about -10 dB at every callback size. In-phase loops do not dip with any
  engine.
- Seek and direction change: a dip lasting one callback, from the
  one-callback crossfade between old and new material. Its depth depends on
  their relative phase: up to -11 dB on a seek and -17 dB on a direction
  change, with linear as deep as the stretchers.
- Level against tempo: EnginePregain's speed gain also applies with keylock
  on: -2.4 dB at tempo 0.6 and -0.7 dB at 0.85. Below gain 0.9 it boosts
  by up to +1 dB at tempo 1.5. This explains "quieter at slower tempo" on
  PR 15902. The boost, plus any peak overshoot from the stretcher, may also
  explain the clipping at +50 % reported there.

## Controls

- Signalsmith's loop dips are about as deep as linear's at both rates. On the
  third-of-a-beat loop its worst wrap click is -23 dB against -32 dB or
  lower for the other engines. This fits the "settling noise" in the
  reviewer's December screenshot. Start did not reproduce the bent ramp from
  February, which was on an older revision that reset on pause. The seek
  ramp was reported on 6 December 2026, after the tested revision ca2d43712e
  was committed. We did not reproduce it either and do not know why.
- Rubber Band R3 at a 48 kHz engine and tempo 1.0 plays a pure sine 3.4 dB
  too loud (peak 0.74 instead of 0.50). Programme material is only +0.1 dB.
- SoundTouch clicks land 15 ms early to 9 ms late, depending on tempo.

## Loop crossfade with a fixed length

The loop figures above are from before "ReadAheadManager: use a fixed length
for the loop crossfade". Since then the crossfade covers the last 256 track
frames (5.8 ms) before the wrap. Measured with `loop_wraps.py` at tempo 1.0
and a 44.1 kHz engine, on loops that end 180 degrees out of phase:

| Engine, callback | below -3 dB, median/worst (ms) | click, median/worst (dB) |
| --- | --- | --- |
| linear 256 | 2.3/3.8 -> 3.8/3.8 | -38.9/-20.8 -> -41.9/-41.8 |
| linear 1024 | 7.6/16.1 -> 3.8/3.8 | -44.5/-32.4 -> -41.9/-41.8 |
| linear 4096 | 29.3/61.2 -> 3.8/3.8 | -50.2/-37.2 -> -41.9/-41.8 |
| SoundTouch, all | 2.8/5.0 -> 3.8/3.8 | -40.7/-36.1 -> -41.9/-41.8 |
| Rubber Band R3, all | 2.4/3.9 -> 3.9/3.9 | -39.1/-20.8 -> -42.1/-41.9 |
| Bungee, all | 4.4/8.4 -> 3.8/3.8 | -41.7/-20.8 -> -41.9/-41.8 |

- The length is a compromise. Per doubling, the click drops by about 6 dB
  for short lengths and the dip lasts twice as long: 64 frames give 1.1 ms
  and -33 dB, 128 give 2.1 ms and -36 dB, 512 give 8.3 ms and -45 dB.
- In-phase loops, steady playback and transitions are unchanged.
- The Signalsmith click on the third-of-a-beat loop is gone: worst
  `click_db` -23 dB before, -46 dB after. Only the crossfade changed, so the
  likely cause is a very short last read before the wrap.
- Away from tempo 1.0 Rubber Band R3 smears the wrap itself. The clicks are
  gone there too, but opposite-phase dips last slightly longer than before
  (at tempo 1.4 the median is 5.3 instead of 4.0 ms).
