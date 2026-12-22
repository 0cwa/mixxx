#!/usr/bin/env python3
"""Turn ScalerQualityTest output (metrics.jsonl, plots.jsonl) into report.html.

Usage: report.py <out-dir> [<out-dir> ...]

Several directories are merged (e.g. a Bungee run and a Signalsmith control
run). Standard library only.
"""

import html
import json
import math
import sys
from pathlib import Path

ENGINE_ORDER = ["linear", "soundtouch", "rb_r3", "bungee", "signalsmith"]
COLORS = {
    "linear": "#7a7a7a",
    "soundtouch": "#b07aa1",
    "rb_r3": "#4e79a7",
    "bungee": "#e15759",
    "signalsmith": "#f28e2b",
}


def load(dirs):
    metrics, plots = {}, {}
    for d in dirs:
        d = Path(d)
        for line in (d / "metrics.jsonl").read_text().splitlines():
            if line.strip():
                m = json.loads(line)
                metrics[m["name"]] = m
        p = d / "plots.jsonl"
        if p.exists():
            for line in p.read_text().splitlines():
                if line.strip():
                    o = json.loads(line)
                    plots[o["name"]] = o
    return metrics, plots


def engines_in(metrics):
    present = {m["engine"] for m in metrics.values()}
    return [e for e in ENGINE_ORDER if e in present]


def fmt(v, digits=1):
    if v is None:
        return "–"
    if isinstance(v, bool):
        return "yes" if v else "no"
    if isinstance(v, (int,)) and not isinstance(v, bool):
        return str(v)
    if isinstance(v, float) and (math.isnan(v) or math.isinf(v)):
        return "–"
    return f"{v:.{digits}f}"


def table(headers, rows, cls=""):
    out = [f'<table class="{cls}"><thead><tr>']
    out += [f"<th>{html.escape(h)}</th>" for h in headers]
    out.append("</tr></thead><tbody>")
    for r in rows:
        out.append("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>")
    out.append("</tbody></table>")
    return "".join(out)


def bad(text, cond):
    return f'<span class="bad">{text}</span>' if cond else text


# ------------------------------------------------------------------ SVG plots


def line_plot(
    series,
    x_step,
    title,
    y_label,
    y_min,
    y_max,
    x_label="ms",
    x0=0.0,
    width=640,
    height=220,
    markers=(),
):
    """series: list of (label, color, [y...]). x = x0 + i * x_step."""
    pad_l, pad_r, pad_t, pad_b = 48, 10, 24, 30
    w, h = width - pad_l - pad_r, height - pad_t - pad_b
    n = max((len(s[2]) for s in series), default=1)
    x_max = x0 + (n - 1) * x_step

    def px(x):
        return pad_l + (x - x0) / max(1e-9, (x_max - x0)) * w

    def py(y):
        y = min(max(y, y_min), y_max)
        return pad_t + (1 - (y - y_min) / (y_max - y_min)) * h

    parts = [
        f'<svg viewBox="0 0 {width} {height}" class="plot" role="img">',
        f'<text x="{pad_l}" y="15" class="pt">{html.escape(title)}</text>',
    ]
    # grid
    steps = 5
    for i in range(steps + 1):
        y = y_min + (y_max - y_min) * i / steps
        parts.append(
            f'<line x1="{pad_l}" x2="{pad_l + w}" y1="{py(y):.1f}"'
            f' y2="{py(y):.1f}" class="grid"/>'
        )
        parts.append(
            f'<text x="{pad_l - 4}" y="{py(y) + 3:.1f}" class="tick"'
            f' text-anchor="end">{y:g}</text>'
        )
    for i in range(6):
        x = x0 + (x_max - x0) * i / 5
        parts.append(
            f'<text x="{px(x):.1f}" y="{pad_t + h + 14}" class="tick"'
            f' text-anchor="middle">{x:.0f}</text>'
        )
    parts.append(
        f'<text x="{pad_l + w}" y="{height - 2}" class="tick"'
        f' text-anchor="end">{html.escape(x_label)}</text>'
    )
    parts.append(
        f'<text x="4" y="{pad_t - 6}"'
        f' class="tick">{html.escape(y_label)}</text>'
    )
    for mx, ml in markers:
        parts.append(
            f'<line x1="{px(mx):.1f}" x2="{px(mx):.1f}" y1="{pad_t}"'
            f' y2="{pad_t + h}" class="marker"/>'
        )
        parts.append(
            f'<text x="{px(mx) + 3:.1f}" y="{pad_t + 10}"'
            f' class="tick">{html.escape(ml)}</text>'
        )
    for label, color, ys in series:
        pts = " ".join(
            f"{px(x0 + i * x_step):.1f},{py(y):.1f}" for i, y in enumerate(ys)
        )
        parts.append(
            f'<polyline points="{pts}" fill="none" stroke="{color}"'
            ' stroke-width="1.3"/>'
        )
    # legend
    lx = pad_l + 6
    for label, color, _ in series:
        parts.append(
            f'<rect x="{lx}" y="{pad_t + h - 12}" width="10" height="3"'
            f' fill="{color}"/>'
        )
        parts.append(
            f'<text x="{lx + 13}" y="{pad_t + h - 8}"'
            f' class="tick">{html.escape(label)}</text>'
        )
        lx += 14 + 7 * len(label) + 10
    parts.append("</svg>")
    return "".join(parts)


def waveform_panel(
    plots, names_labels, key, title, sr=44100, y=1.0, markers=()
):
    series = []
    for name, label, color in names_labels:
        p = plots.get(name)
        if p and key in p:
            series.append((label, color, p[key]))
    if not series:
        return ""
    half_ms = len(series[0][2]) / 2 / sr * 1000
    return line_plot(
        series,
        1000.0 / sr,
        title,
        "amplitude",
        -y,
        y,
        x0=-half_ms,
        markers=markers,
    )


# ------------------------------------------------------------------ sections


def section_steady(metrics, engines):
    out = [
        "<h2>Steady playback, 440 Hz sine at −6 dBFS</h2>",
        (
            "<p>Level is relative to the linear scaler at the same speed, so"
            " the shared EnginePregain vinyl-emulation gain cancels out. AM"
            " depth is the spread of the per-millisecond peak envelope"
            " (p99/p1). Modulation is the strongest envelope component between"
            " 0.5 and 100 Hz. SNR is a per-block sine fit. Residual is the"
            " sine-annihilating filter output (clicks) relative to"
            " amplitude.</p>"
        ),
    ]
    for buf in (256, 1024, 4096):
        rows = []
        for e in engines:
            for t in (0.6, 0.85, 1.0, 1.4, 1.5):
                m = metrics.get(f"steady_{e}_b{buf}_t{t:.2f}")
                lin = metrics.get(f"steady_linear_b{buf}_t{t:.2f}")
                if not m or "steady" not in m:
                    continue
                s = m["steady"]
                rel = s["rms_db"] - lin["steady"]["rms_db"] if lin else None
                rows.append(
                    [
                        (
                            e
                            if m.get("engine_active")
                            else bad(e + " (inactive)", True)
                        ),
                        fmt(t, 2),
                        bad(fmt(rel, 2), rel is not None and abs(rel) > 0.5),
                        fmt(s["rms_db"], 2),
                        fmt(m["expected_speed_gain_db"], 2),
                        bad(fmt(s["am_depth_db"], 2), s["am_depth_db"] > 1.0),
                        f'{fmt(s["mod_pct"], 1)}% @ {fmt(s["mod_hz"], 1)} Hz',
                        fmt(s["freq_std_cents"], 2),
                        fmt(s["snr_median_db"], 1),
                        fmt(s["snr_min_db"], 1),
                        fmt(s["residual_baseline_db"], 1),
                        fmt(s["residual_max_db"], 1),
                        bad(str(s["dropouts"]), s["dropouts"] > 0),
                    ]
                )
        out.append(f"<h3>Callback {buf} frames ({buf / 44.1:.1f} ms)</h3>")
        out.append(
            table(
                [
                    "engine",
                    "tempo",
                    "level vs linear dB",
                    "level dB",
                    "pregain speed gain dB",
                    "AM depth dB",
                    "envelope modulation",
                    "pitch wobble cents (sd)",
                    "SNR median dB",
                    "SNR worst dB",
                    "residual median dB",
                    "residual max dB",
                    "dropouts",
                ],
                rows,
            )
        )
    return "".join(out)


def section_reverse(metrics, engines):
    rows = []
    for buf in (256, 1024, 4096):
        for e in engines:
            for t in (0.85, 1.0):
                m = metrics.get(f"reverse_{e}_b{buf}_t{t:.2f}")
                c = metrics.get(f"clicksrev_{e}_b{buf}_t{t:.2f}")
                if not m or "steady" not in m:
                    continue
                s = m["steady"]
                rows.append(
                    [
                        e,
                        buf,
                        fmt(t, 2),
                        fmt(s["rms_db"], 2),
                        fmt(s["am_depth_db"], 2),
                        fmt(s["snr_median_db"], 1),
                        fmt(s["residual_max_db"], 1),
                        str(s["dropouts"]),
                        fmt(c["clicks"]["offset_ms_median"], 2) if c else "–",
                    ]
                )
    return "<h2>Reverse playback</h2>" + table(
        [
            "engine",
            "buffer",
            "tempo",
            "level dB",
            "AM depth dB",
            "SNR dB",
            "residual max dB",
            "dropouts",
            "click offset ms",
        ],
        rows,
    )


def section_clicks(metrics, engines):
    out = [
        "<h2>Timing and transients (click track)</h2>",
        (
            "<p>Offset: where the click's energy centroid is heard, minus"
            " where Mixxx's reported play position says that click should be,"
            " in output milliseconds. Positive = audio late. Width: time the"
            " click's 1 ms energy stays within 20 dB of its peak (source ≈ 2"
            " ms). Pre-echo: energy 8–40 ms before the click relative to its"
            " peak.</p>"
        ),
    ]
    rows = []
    for e in engines:
        for buf in (256, 1024, 4096):
            for t in (0.6, 0.85, 1.0, 1.4, 1.5):
                m = metrics.get(f"clicks_{e}_b{buf}_t{t:.2f}")
                if not m or "clicks" not in m:
                    continue
                c = m["clicks"]
                rows.append(
                    [
                        e,
                        buf,
                        fmt(t, 2),
                        str(c["count"]),
                        bad(
                            fmt(c["offset_ms_median"], 2),
                            abs(c["offset_ms_median"]) > 5,
                        ),
                        (
                            f'{fmt(c["offset_ms_min"], 2)} …'
                            f' {fmt(c["offset_ms_max"], 2)}'
                        ),
                        fmt(c["width_ms_median"], 1),
                        fmt(c["pre_echo_db_median"], 1),
                        fmt(c["peak_ratio_median"], 2),
                    ]
                )
    out.append(
        table(
            [
                "engine",
                "buffer",
                "tempo",
                "clicks",
                "offset ms (median)",
                "offset range",
                "width ms",
                "pre-echo dB",
                "peak ratio",
            ],
            rows,
        )
    )
    return "".join(out)


def section_music(metrics, engines):
    rows = []
    for e in engines:
        for t in (0.6, 0.85, 1.0, 1.4, 1.5):
            m = metrics.get(f"music_{e}_b1024_t{t:.2f}")
            lin = metrics.get(f"music_linear_b1024_t{t:.2f}")
            if not m or "music" not in m:
                continue
            mu = m["music"]
            rel = (
                20 * math.log10(mu["rms"] / lin["music"]["rms"])
                if lin
                else None
            )
            rows.append(
                [
                    e,
                    fmt(t, 2),
                    fmt(mu["peak"], 3),
                    bad(fmt(mu["peak_db_re_source"], 2), mu["peak"] >= 1.0),
                    bad(str(mu["clipped_samples"]), mu["clipped_samples"] > 0),
                    fmt(rel, 2),
                    fmt(m["expected_speed_gain_db"], 2),
                ]
            )
    return (
        "<h2>Near full-scale programme (peak 0.95), callback"
        " 1024</h2><p>Programme section with kick and hats. Peak is the deck"
        " output after EnginePregain. Level vs linear is RMS relative to the"
        " linear scaler at the same speed.</p>"
        + table(
            [
                "engine",
                "tempo",
                "peak",
                "peak dB re source",
                "samples ≥ 1.0",
                "RMS vs linear dB",
                "pregain speed gain dB",
            ],
            rows,
        )
        + section_gain(metrics, engines)
        + section_chord(metrics, engines)
    )


def section_gain(metrics, engines):
    rows = []
    for e in engines:
        a = metrics.get(f"musicgain08_{e}_b1024_t1.00")
        b = metrics.get(f"musicgain08_{e}_b1024_t1.50")
        if not a or not b:
            continue
        rows.append(
            [
                e,
                fmt(a["music"]["peak"], 3),
                fmt(b["music"]["peak"], 3),
                fmt(20 * math.log10(b["music"]["rms"] / a["music"]["rms"]), 2),
                bad(
                    str(b["music"]["clipped_samples"]),
                    b["music"]["clipped_samples"] > 0,
                ),
            ]
        )
    return (
        "<h3>Deck gain knob at 0.8 (a hot track turned"
        " down)</h3><p>EnginePregain's vinyl emulation boosts faster playback"
        " up to a total gain of 0.9 when the knob is below 0.9. Same for every"
        " scaler.</p>"
        + table(
            [
                "engine",
                "peak at 1.0",
                "peak at 1.5",
                "RMS 1.5 vs 1.0 dB",
                "samples ≥ 1.0 at 1.5",
            ],
            rows,
        )
    )


def section_chord(metrics, engines):
    rows = []
    for e in engines:
        for t in (0.6, 0.85, 1.0, 1.4, 1.5):
            m = metrics.get(f"chord_{e}_b1024_t{t:.2f}")
            lin = metrics.get(f"chord_linear_b1024_t{t:.2f}")
            if not m or "chord" not in m:
                continue
            c = m["chord"]
            rows.append(
                [
                    e,
                    fmt(t, 2),
                    bad(fmt(c["env_mod_pct"], 2), c["env_mod_pct"] > 1.0),
                    fmt(c["env_mod_hz"], 2),
                    fmt(c["env_depth_db"], 2),
                    fmt(lin["chord"]["env_mod_pct"], 2) if lin else "–",
                    (
                        fmt(20 * math.log10(c["rms"] / lin["chord"]["rms"]), 2)
                        if lin
                        else "–"
                    ),
                ]
            )
    return (
        "<h3>Sustained 7-note chord: slow envelope modulation (tremolo"
        " check)</h3><p>RMS envelope in 5 ms windows; strongest component"
        " between 1 and 40 Hz as a percentage of the mean, and the p99/p1"
        " spread. The linear scaler shows the chord's own envelope.</p>"
        + table(
            [
                "engine",
                "tempo",
                "modulation %",
                "at Hz",
                "envelope spread dB",
                "linear modulation %",
                "RMS vs linear dB",
            ],
            rows,
        )
    )


def section_loops(metrics, plots, engines):
    out = [
        "<h2>Loop wraps (sine)</h2>",
        (
            "<p>Each row covers every wrap after the first 0.5 s. Dip: lowest"
            " peak envelope within ±half a loop (max 100 ms) of the wrap,"
            " relative to the expected amplitude. Click: largest sine-residual"
            " spike there. Loop names: <em>half</em> = loop end is 180° out of"
            " phase with loop start, <em>whole</em> = exact number of periods,"
            " <em>third</em> = 0.33 period off. long ≈ 1 s, beat ≈ 250 ms,"
            " short ≈ 62 ms.</p>"
        ),
    ]
    rows = []
    for e in engines:
        for buf in (256, 1024, 4096):
            for t in (0.85, 1.0, 1.4):
                for ln in (
                    "long_half",
                    "beat_half",
                    "short_half",
                    "beat_whole",
                    "beat_third",
                ):
                    m = metrics.get(f"loop_{e}_b{buf}_t{t:.2f}_{ln}")
                    if not m or "loop_wraps" not in m:
                        continue
                    lw = m["loop_wraps"]
                    rows.append(
                        [
                            e,
                            buf,
                            fmt(t, 2),
                            ln,
                            str(lw["count"]),
                            bad(
                                fmt(lw["dip_db_median"], 1),
                                lw["dip_db_median"] < -3,
                            ),
                            bad(
                                fmt(lw["dip_db_worst"], 1),
                                lw["dip_db_worst"] < -6,
                            ),
                            fmt(lw["overshoot_db_worst"], 1),
                            fmt(lw["click_db_median"], 1),
                            fmt(lw["click_db_worst"], 1),
                            (
                                str(m["steady"]["dropouts"])
                                if "steady" in m
                                else "–"
                            ),
                        ]
                    )
    out.append(
        table(
            [
                "engine",
                "buffer",
                "tempo",
                "loop",
                "wraps",
                "dip dB (median)",
                "dip dB (worst)",
                "overshoot dB",
                "click dB (median)",
                "click dB (worst)",
                "dropouts",
            ],
            rows,
        )
    )
    return "".join(out)


def section_events(metrics, engines, kind_prefix, title, note, labels=None):
    out = [f"<h2>{html.escape(title)}</h2><p>{note}</p>"]
    rows = []
    for e in engines:
        for buf in (256, 1024, 4096):
            for t in (0.85, 1.0):
                m = metrics.get(f"{kind_prefix}_{e}_b{buf}_t{t:.2f}")
                if not m:
                    continue
                for ev in m.get("events", []):
                    if labels and ev["label"] not in labels:
                        continue
                    rows.append(
                        [
                            e,
                            buf,
                            fmt(t, 2),
                            ev["label"],
                            bad(
                                fmt(ev["dip_db"], 1),
                                ev["dip_db"] < -6
                                and ev["label"] not in ("start", "stop"),
                            ),
                            bad(fmt(ev["sag_db"], 1), ev["sag_db"] > 1.0),
                            fmt(ev["reach_ms"], 1),
                            bad(fmt(ev["settle_ms"], 1), ev["settle_ms"] > 60),
                            fmt(ev["below_1db_ms"], 1),
                            fmt(ev["overshoot_db"], 1),
                            bad(fmt(ev["click_db"], 1), ev["click_db"] > -40),
                        ]
                    )
                if "stop_to_minus40db_ms" in m:
                    rows.append(
                        [
                            e,
                            buf,
                            fmt(t, 2),
                            "stop fade",
                            "",
                            bad(
                                fmt(m["stop_bump_db"], 1),
                                m["stop_bump_db"] > 1.0,
                            ),
                            fmt(m["stop_to_minus40db_ms"], 1),
                            "",
                            "",
                            "",
                            "",
                        ]
                    )
    out.append(
        table(
            [
                "engine",
                "buffer",
                "tempo",
                "event",
                "dip dB",
                "sag dB",
                "reach −1 dB ms",
                "settle ±1 dB ms",
                "time below −1 dB ms",
                "overshoot dB",
                "click dB",
            ],
            rows,
        )
    )
    return "".join(out)


def section_tempo(metrics, engines):
    out = ["<h2>Tempo steps during playback (1.0 → 0.85 → 1.4 → 1.0)</h2>"]
    rows = []
    for e in engines:
        for buf in (256, 1024, 4096):
            m = metrics.get(f"tempochange_{e}_b{buf}_t1.00")
            if not m:
                continue
            for ev in m.get("events", []):
                rows.append(
                    [
                        e,
                        buf,
                        ev["label"],
                        bad(fmt(ev["dip_db"], 1), ev["dip_db"] < -3),
                        bad(fmt(ev["sag_db"], 1), ev["sag_db"] > 1.0),
                        fmt(ev["settle_ms"], 1),
                        fmt(ev["overshoot_db"], 1),
                        bad(fmt(ev["click_db"], 1), ev["click_db"] > -40),
                    ]
                )
    out.append(
        table(
            [
                "engine",
                "buffer",
                "event",
                "dip dB",
                "sag dB",
                "settle ±1 dB ms",
                "overshoot dB",
                "click dB",
            ],
            rows,
        )
    )
    return "".join(out)


def section_timing(metrics, engines):
    rows = []
    for e in engines:
        for buf in (256, 1024):
            for t in (0.85, 1.0, 1.5):
                m = metrics.get(f"timing_{e}_b{buf}_t{t:.2f}")
                if not m:
                    continue
                tm = m["timing"]
                rows.append(
                    [
                        e,
                        buf,
                        fmt(t, 2),
                        fmt(tm["mean_ms"], 3),
                        fmt(tm["p99_ms"], 3),
                        fmt(tm["max_ms"], 3),
                        fmt(tm["mean_pct_of_callback"], 1),
                        bad(
                            fmt(tm["max_pct_of_callback"], 1),
                            tm["max_pct_of_callback"] > 50,
                        ),
                    ]
                )
    return (
        "<h2>Processing time per callback</h2><p>Wall time of one"
        " EngineMixer::process call with one deck playing, measured on its own"
        " (no other harness runs in parallel). Includes ReadAheadManager,"
        " CachingReader and mixing, so compare against linear.</p>"
        + table(
            [
                "engine",
                "buffer",
                "tempo",
                "mean ms",
                "p99 ms",
                "max ms",
                "mean % of callback",
                "max % of callback",
            ],
            rows,
        )
    )


def plot_section(metrics, plots, engines):
    out = ["<h2>Plots</h2>"]

    def set(name_fmt, key, engines_=engines):
        s = []
        for e in engines_:
            p = plots.get(name_fmt.format(e=e))
            if p and key in p:
                s.append((e, COLORS[e], p[key]))
        return s

    # Loop wrap averaged envelopes
    for buf, t, ln in (
        (1024, 1.0, "beat_half"),
        (256, 1.0, "beat_half"),
        (1024, 0.85, "beat_half"),
        (1024, 1.0, "beat_whole"),
        (1024, 1.0, "short_half"),
    ):
        s = set(f"loop_{{e}}_b{buf}_t{t:.2f}_{ln}", "wrap_avg_env_db")
        if s:
            n = len(s[0][2])
            out.append(
                line_plot(
                    s,
                    0.5,
                    f"Loop wrap, envelope averaged over wraps: {ln}, buffer"
                    f" {buf}, tempo {t}",
                    "dB",
                    -24,
                    3,
                    x0=-(n / 2) * 0.5,
                    markers=[(0, "wrap")],
                )
            )
    for buf in (1024, 256):
        for e in engines:
            p = plots.get(f"loop_{e}_b{buf}_t1.00_beat_half")
            if p and "excerpt_wrap" in p:
                out.append(
                    waveform_panel(
                        plots,
                        [(f"loop_{e}_b{buf}_t1.00_beat_half", e, COLORS[e])],
                        "excerpt_wrap",
                        f"Worst loop wrap waveform: {e}, buffer {buf},"
                        " tempo 1.0",
                        y=0.6,
                        markers=[(0, "wrap")],
                    )
                )
    # Seek envelopes
    for buf in (256, 1024, 4096):
        s = set(f"seek_{{e}}_b{buf}_t1.00", "env_db")
        if s:
            # window around the seek at 1.2 s
            s = [(lbl, c, ys[1100:1700]) for lbl, c, ys in s]
            out.append(
                line_plot(
                    s,
                    1.0,
                    f"Seek at 1200 ms: peak envelope, buffer {buf}, tempo 1.0",
                    "dB",
                    -30,
                    3,
                    x0=1100,
                    markers=[(1200, "seek")],
                )
            )
    for e in engines:
        p = plots.get(f"seek_{e}_b256_t1.00")
        if p and "excerpt_0" in p:
            out.append(
                waveform_panel(
                    plots,
                    [(f"seek_{e}_b256_t1.00", e, COLORS[e])],
                    "excerpt_0",
                    f"Seek waveform: {e}, buffer 256",
                    y=0.6,
                    markers=[(0, "seek")],
                )
            )
    # Start envelopes
    for buf in (256, 1024, 4096):
        s = set(f"startstop_{{e}}_b{buf}_t1.00", "env_db")
        if s:
            s = [(lbl, c, ys[0:300]) for lbl, c, ys in s]
            out.append(
                line_plot(
                    s,
                    1.0,
                    f"Play start: peak envelope, buffer {buf}, tempo 1.0",
                    "dB",
                    -40,
                    3,
                    markers=[(0, "play")],
                )
            )
    for e in engines:
        p = plots.get(f"startstop_{e}_b256_t1.00")
        if p and "excerpt_start" in p:
            out.append(
                waveform_panel(
                    plots,
                    [(f"startstop_{e}_b256_t1.00", e, COLORS[e])],
                    "excerpt_start",
                    f"Play start waveform (0–50 ms): {e}, buffer 256",
                    y=0.6,
                )
            )
    # Reverse toggle and tempo change envelopes
    for buf in (256, 1024):
        s = set(f"revtoggle_{{e}}_b{buf}_t1.00", "env_db")
        if s:
            s = [(lbl, c, ys[1100:2500]) for lbl, c, ys in s]
            out.append(
                line_plot(
                    s,
                    1.0,
                    f"Reverse on at 1200 ms, off at 1900 ms: buffer {buf}",
                    "dB",
                    -30,
                    3,
                    x0=1100,
                    markers=[(1200, "rev on"), (1900, "rev off")],
                )
            )
        s = set(f"tempochange_{{e}}_b{buf}_t1.00", "env_db")
        if s:
            s = [(lbl, c, ys[1000:3300]) for lbl, c, ys in s]
            out.append(
                line_plot(
                    s,
                    1.0,
                    f"Tempo steps at 1200/2000/2800 ms: buffer {buf}",
                    "dB",
                    -12,
                    3,
                    x0=1000,
                    markers=[(1200, "0.85"), (2000, "1.4"), (2800, "1.0")],
                )
            )
    # Steady envelope (tremolo)
    for buf, t in ((256, 0.85), (1024, 0.85), (1024, 0.6)):
        s = set(f"steady_{{e}}_b{buf}_t{t:.2f}", "env_db")
        if s:
            s = [(lbl, c, ys[700:2900]) for lbl, c, ys in s]
            out.append(
                line_plot(
                    s,
                    1.0,
                    f"Steady playback peak envelope: buffer {buf}, tempo {t}",
                    "dB",
                    -6,
                    2,
                    x0=700,
                )
            )
    # Click
    for e in engines:
        p = plots.get(f"clicks_{e}_b1024_t0.85")
        if p and "excerpt_click" in p:
            out.append(
                waveform_panel(
                    plots,
                    [(f"clicks_{e}_b1024_t0.85", e, COLORS[e])],
                    "excerpt_click",
                    f"Click at tempo 0.85 (0 = reported position): {e}",
                    y=1.0,
                    markers=[(0, "expected")],
                )
            )
    return "".join(out)


CSS = """
:root { --bg:#fff; --fg:#1d1d1f; --muted:#666; --grid:#e4e4e4;
  --bad:#c0392b; --row:#f6f6f6; }
@media (prefers-color-scheme: dark) { :root:not([data-theme="light"]) {
  --bg:#17181a; --fg:#e8e8e8; --muted:#a0a0a0; --grid:#333; --bad:#ff7b6b;
  --row:#202124; } }
:root[data-theme="dark"] { --bg:#17181a; --fg:#e8e8e8; --muted:#a0a0a0;
  --grid:#333; --bad:#ff7b6b; --row:#202124; }
body { background:var(--bg); color:var(--fg);
  font:14px/1.45 system-ui, sans-serif; margin:0 auto;
  max-width:1100px; padding:16px; }
h1 { font-size:22px; } h2 { font-size:18px; margin-top:32px;
  } h3 { font-size:15px; }
p { color:var(--muted); max-width:80ch; }
.tw { overflow-x:auto; }
table { border-collapse:collapse; font-size:12px; margin:8px 0 16px;
  font-variant-numeric:tabular-nums; }
th, td { padding:3px 7px; text-align:right;
  border-bottom:1px solid var(--grid); white-space:nowrap; }
th { position:sticky; top:0; background:var(--bg); }
td:first-child, th:first-child { text-align:left; }
tbody tr:nth-child(even) { background:var(--row); }
.bad { color:var(--bad); font-weight:600; }
svg.plot { width:100%; max-width:760px; display:block; margin:10px 0 18px; }
svg .grid { stroke:var(--grid); } svg .tick, svg .pt { fill:var(--muted);
  font-size:10px; }
svg .pt { font-size:12px; fill:var(--fg);
  } svg .marker { stroke:var(--muted); stroke-dasharray:3 3; }
"""


def main():
    dirs = sys.argv[1:]
    if not dirs:
        print(__doc__)
        sys.exit(2)
    metrics, plots = load(dirs)
    engines = engines_in(metrics)
    inactive = [n for n, m in metrics.items() if not m.get("engine_active")]
    inactive_list = (": " + ", ".join(inactive[:10])) if inactive else ""
    body = [
        f"<h1>Keylock scaler audio quality</h1><p>{len(metrics)} runs,"
        " engines: "
        f"{', '.join(engines)}. Inactive-engine runs (excluded from"
        " conclusions): "
        f"{len(inactive)}{inactive_list}</p>"
    ]
    body.append(plot_section(metrics, plots, engines))
    body.append(section_steady(metrics, engines))
    body.append(section_music(metrics, engines))
    body.append(section_clicks(metrics, engines))
    body.append(section_reverse(metrics, engines))
    body.append(section_loops(metrics, plots, engines))
    body.append(
        section_events(
            metrics,
            engines,
            "startstop",
            "Play start and stop",
            "Start: envelope from the play press (frame 0). Sag = largest drop"
            " below the running maximum after the start (a 'rises, sags, rises"
            " again' ramp shows as sag > 0).",
        )
    )
    body.append(
        section_events(
            metrics,
            engines,
            "seek",
            "Seek while playing",
            "Seek at 1.2 s to 6.0 s + 0.37 period. Dip/sag/settle relative to"
            " the expected amplitude.",
        )
    )
    body.append(
        section_events(
            metrics,
            engines,
            "revtoggle",
            "Direction changes while playing",
            "",
        )
    )
    body.append(section_tempo(metrics, engines))
    body.append(section_timing(metrics, engines))
    doc = (
        "<!doctype html><html><head><meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        f"<title>Scaler audio quality</title><style>{CSS}</style></head><body>"
        + "".join(body)
        .replace("<table", "<div class='tw'><table")
        .replace("</table>", "</table></div>")
        + "</body></html>"
    )
    out = Path(dirs[0]) / "report.html"
    out.write_text(doc)
    print(out)


if __name__ == "__main__":
    main()
