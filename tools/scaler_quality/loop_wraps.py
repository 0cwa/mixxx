#!/usr/bin/env python3
"""Dip depth, dip duration and click energy at each loop wrap.

Usage: loop_wraps.py [--tempo T] <Loops output directory> [<directory> ...]

Needs recordings made with MIXXX_SCALER_QUALITY_RAW=1. The amplitude of the
sine is computed from three neighboring samples, so unlike dip_db in
metrics.jsonl it is not smoothed and resolves dips of a millisecond.

Columns, median (and worst) over all wraps of a run:
  dip    lowest amplitude relative to the undisturbed sine, 1 ms average
  <-3dB  time the amplitude stays below -3 dB
  <-12dB time the amplitude stays below -12 dB
  click  energy that does not belong to the sine. 0 dB is the energy of a
         sudden step as large as the amplitude of the sine.
"""

import argparse
import array
import json
import math
import pathlib
import statistics

SINE_HZ = 440.0


def db(value):
    return 10 * math.log10(max(value, 1e-12))


def analyse(directory, run, wraps):
    samples = array.array("f")
    samples.frombytes((directory / f"{run['name']}.f32").read_bytes())
    rate = run["engine_rate"]
    keylock = run["engine"] != "linear"
    omega = 2 * math.pi * SINE_HZ * (1 if keylock else run["tempo"]) / rate
    cos2, sin2 = 2 * math.cos(omega), 2 * math.sin(omega)

    def power(i):
        """Squared amplitude of the sine through samples i-1, i, i+1"""
        slope = (samples[i + 1] - samples[i - 1]) / sin2
        return samples[i] ** 2 + slope**2

    first = int(0.5 * rate)
    ref = statistics.median(
        power(i) for i in range(first, len(samples) - 1, 7)
    )
    half = min(
        int(run["loop_len_ms"] / 1000 / run["tempo"] * rate / 2), rate // 10
    )
    smooth = rate // 1000
    result = []
    for wrap in wraps:
        begin, end = int(wrap) - half, int(wrap) + half
        level = [power(i) / ref for i in range(begin, end)]
        mean = sum(level[:smooth])
        lowest = mean
        for i in range(smooth, len(level)):
            mean += level[i] - level[i - smooth]
            lowest = min(lowest, mean)
        residual = sum(
            (samples[i + 1] - cos2 * samples[i] + samples[i - 1]) ** 2
            for i in range(begin, end)
        )
        result.append(
            (
                db(lowest / smooth),
                1000 * sum(v < 10**-0.3 for v in level) / rate,
                1000 * sum(v < 10**-1.2 for v in level) / rate,
                db(residual / (2 * ref)),
            )
        )
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--tempo", type=float)
    parser.add_argument("directories", nargs="+", type=pathlib.Path)
    args = parser.parse_args()
    for directory in args.directories:
        print(directory)
        print(
            f"{'run':42s} {'dip dB':>15s} {'<-3dB ms':>13s} "
            f"{'<-12dB ms':>13s} {'click dB':>15s}"
        )
        with open(directory / "plots.jsonl") as file:
            wraps = {
                p["name"]: p.get("wraps", []) for p in map(json.loads, file)
            }
        with open(directory / "metrics.jsonl") as file:
            runs = [json.loads(line) for line in file]
        for run in runs:
            name = run["name"]
            if run["kind"] != "loop" or not wraps.get(name):
                continue
            if args.tempo and run["tempo"] != args.tempo:
                continue
            dip, dip3, dip12, click = zip(
                *analyse(directory, run, wraps[name])
            )
            med = statistics.median
            print(
                f"{name:42s} {med(dip):7.1f} {min(dip):7.1f} "
                f"{med(dip3):6.1f} {max(dip3):6.1f} "
                f"{med(dip12):6.1f} {max(dip12):6.1f} "
                f"{med(click):7.1f} {max(click):7.1f}"
            )


if __name__ == "__main__":
    main()
