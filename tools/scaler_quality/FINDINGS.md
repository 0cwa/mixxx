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

## Loops joined by Bungee

With `bungee-splice-grain.patch`, Bungee joins the loop end and the loop start
itself. 440 Hz sine, 44.1 kHz engine, callbacks of 1024 frames, loops of about
250 ms that end 180 degrees out of phase. Median and worst of all wraps:

| Tempo | dip (dB) | below -3 dB (ms) | click (dB) |
| --- | --- | --- | --- |
| 0.85 | -18.1/-20.2 -> 0.0/0.0 | 4.9/5.5 -> 0/0 | -41.8/-41.6 -> -76.3/-76.0 |
| 1.0 | -19.9/-19.9 -> 0.0/0.0 | 3.8/3.8 -> 0/0 | -41.9/-41.8 -> -55.8/-55.8 |
| 1.4 | -11.9/-15.2 -> -0.1/-0.1 | 7.1/9.5 -> 0/0 | -42.2/-42.1 -> -76.6/-76.3 |

- The dips are the same at 48 and 96 kHz, and gone there as well.
- Steady playback, transitions, and loops that are in phase or shorter than a
  grain (93 ms) are bit-identical. So is everything in the other engines, and
  in Bungee without the patch.
- The play position is the same in all runs of `LoopChanges`.
- A seek or a change of direction still has the crossfade of EngineBuffer. How
  deep it dips depends on the phases, and can be deeper or less deep than
  before.
- At tempo 1.0, one-beat loops in three tracks match
  `loop_jump_reference.cpp` with a difference below -130 dB.
- The price at tempo 1.0: with the crossfade, Bungee returns the track as it
  is, 5.8 ms before the wrap excepted. After a joined wrap the tones are
  turned back to their original phases slowly, bass tones the slowest. The
  waveform differs from the track by -8 to -15 dB in the first 50 ms. The
  rest of the loop is at -17 to -32 dB, or -5 to -31 dB with the jump at the
  point below.

### Where to jump

LoopJumpSearch moves the jump by up to 50 ms. A listener preferred that to a
jump at the exact loop end. Level error within 40 ms of the jump, compared with
the track, in 36 one-beat loops of three tracks (median/worst, dB):

| Tempo | crossfade | exact loop end | chosen point | chosen steadier than exact |
| --- | --- | --- | --- | --- |
| 1.0 | 1.9/3.7 | 3.1/5.0 | 2.9/4.6 | 23 of 36 loops |
| 0.92 | 3.7/4.7 | 3.6/4.8 | 3.6/5.2 | 16 of 36 loops |
| 1.4 | 3.9/5.0 | 4.1/5.1 | 4.1/5.2 | 17 of 36 loops |

- By this measure it helps a little at tempo 1.0 and not at other tempos. It
  was only listened to at tempo 1.0.
- The candidates were moved after these measurements, so that the loop end
  itself is one of them. In 51 loops the chosen point changed by at most 107
  frames (2.4 ms), less than the 128 frames between two candidates.
- The level error does not explain why the crossfade is heard as worse. It
  is short and close to the track everywhere else.
- A step of the search takes 0.07 ms (99 % below 0.21 ms), a complete one 35
  steps for loops longer than 200 ms.
- A callback of 1024 frames takes 0.35 ms in the median, and 0.46 ms at a
  wrap (worst 0.61 ms). The longest ones of all runs were 3 to 5 ms with and
  without the patch, on a machine that was also busy with other work.

### Preserving high-frequency transients and faster bass settling

Two refinements in `bungee-splice-grain.patch` keep the same 23 ms overlap-add
join and identical 440 Hz out-of-phase sine results while improving real music
loops:

- Above bin 180 (~2 kHz at Bungee's ~11 Hz bin spacing across all sample
  rates), `Synthesis::splice()` only continues the phase of narrow tonal peaks
  whose peak energy is at least 6x their edge valleys. Broadband drum and
  cymbal transients keep `rotation = 0`.
- `Synthesis::settle()` adds an ERB-scaled low-frequency glide floor (~1.8 Hz,
  capped at ~32 cents for sub-bass) so bass phase returns within a single beat
  instead of ~1.1 s at 100 Hz, and snaps upper-band rotations back to original
  immediately on broadband onsets (energy jump > 2.5x above ~500 Hz).

Measured on the 1-beat music loops at tempo 1.0 (before -> after):

- Stasis (chosen jump point): loop body error -14.1 -> -20.2 dB.
- The Chain (exact / chosen): loop body error -16.8 / -16.5 -> -20.5 / -20.1 dB;
  high-frequency attack snap error (exact) -2.37 -> -1.64 dB.
- Heartbeats (exact / chosen): loop body error -18.8 / -2.6 -> -21.1 / -6.1 dB;
  high-frequency attack snap error (exact) -0.73 -> +0.04 dB.
