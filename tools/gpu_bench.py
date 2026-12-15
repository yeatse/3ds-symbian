#!/usr/bin/env python3
"""Validate an interleaved GPU replay and compare adjacent controls."""

import argparse
import csv
from pathlib import Path
from statistics import median

VARIANTS = ("draw75", "draw50", "draw25", "no_draw", "tiny", "profile")
SLOTS = 2 * len(VARIANTS) + 1
ROUNDS = 12
STATE = "uniforms texture attrib toggle program buffer fbo upload".split()
STAGES = {1: "block", 2: "prepare", 3: "draw", 4: "tail"}
FIELDS = (
    "mode iteration submit_us finish_us cpu_us draws uniforms texture attrib "
    "toggle program buffer fbo upload commands resources vertices adjacent "
    "unchanged slot phase candidates submit_cpu_us finish_cpu_us prep_us "
    "prep_cpu_us peak_stage peak_at peak_us peak_cpu_us draw_us draw_cpu_us "
    "guest_cpu_us svcs mixes probe_cpu_us check_bytes"
).split()
STREAM_FIELDS = "packed_bytes ebo_indices ebo_draws index_cmp_bytes".split()
BLEND_FIELDS = "copy_draws bypass_draws blend_calls".split()
GROUP_FIELDS = "group_draws group_indices group_bytes".split()
STREAM_VARIANTS = ("packed", "indexed")
STREAM_SLOTS = 13
STREAM_ROUNDS = 8


def read(path):
    """Read a complete run and reject truncated or older formats."""
    rows = []
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.reader(stream)
        fields = next(reader, None)
        if fields not in (
            FIELDS,
            FIELDS + STREAM_FIELDS,
            FIELDS + STREAM_FIELDS + BLEND_FIELDS,
            FIELDS + STREAM_FIELDS + GROUP_FIELDS,
        ):
            raise ValueError("expected a 0.4.51 through 0.4.54 GPU report")
        for i, values in enumerate(reader, 2):
            if len(values) != len(fields):
                raise ValueError(f"line {i}: wrong column count")
            row = dict(zip(fields, values, strict=True))
            for key in fields[1:]:
                row[key] = int(row[key])
            row["wall_us"] = row["submit_us"] + row["finish_us"]
            rows.append(row)
    validate(rows)
    return rows[1:]


def validate(rows):
    """Ensure controls bracket each test and the same inputs were consumed."""
    streams = len(rows) > 1 and rows[1]["mode"] == "base"
    blend = len(rows) > 1 and rows[1]["mode"] == "blend"
    groups = len(rows) > 1 and rows[1]["mode"] == "separate"
    short_run = streams or blend or groups
    slots = STREAM_SLOTS if short_run else SLOTS
    rounds = STREAM_ROUNDS if short_run else ROUNDS
    if len(rows) != 1 + rounds * slots:
        raise ValueError(f"incomplete run, expected {2 + rounds * slots} lines")
    if streams and "packed_bytes" not in rows[0]:
        raise ValueError("missing stream counters")
    if blend and "copy_draws" not in rows[0]:
        raise ValueError("missing blend counters")
    cap, *runs = rows
    if groups and "group_draws" not in cap:
        raise ValueError("missing group counters")
    if groups:
        validate_group(cap, "capture")
    n = cap["draws"]
    if cap["mode"] != "capture" or n <= 0 or cap["candidates"] != n:
        raise ValueError("missing or invalid capture")
    state = STATE
    if streams or groups:
        state = [k for k in STATE if k not in ("buffer", "attrib")]
    if blend:
        state = [k for k in STATE if k != "toggle"] + STREAM_FIELDS
        if not 0 <= cap["copy_draws"] <= n or cap["bypass_draws"]:
            raise ValueError("invalid copy blend capture")
    first = {}
    for i, row in enumerate(runs):
        rnd, slot = divmod(i, slots)
        phase = rnd % 4
        if groups:
            mode = "grouped" if slot % 2 else "separate"
        elif blend:
            mode = "direct" if slot % 2 else "blend"
        elif streams:
            index = (slot // 2 + rnd) % 2
            mode = STREAM_VARIANTS[index] if slot % 2 else "base"
        else:
            index = (slot // 2 + rnd) % len(VARIANTS)
            if rnd >= len(VARIANTS):
                index = -1 - index
            mode = VARIANTS[index] if slot % 2 else "full"
        label = f"line {i + 3} ({mode})"
        actual = tuple(row[k] for k in ("iteration", "slot", "phase", "mode"))
        if actual != (rnd, slot, phase, mode):
            raise ValueError(f"{label}: inconsistent replay order")
        inputs = ("commands", "resources", "candidates")
        if any(row[k] != cap[k] for k in inputs):
            raise ValueError(f"{label}: input size or candidate count changed")
        if any(row[k] != runs[0][k] for k in state):
            raise ValueError(f"{label}: GLES state counts changed")
        lanes = [(n + 3 - ((k - phase) % 4)) // 4 for k in range(4)]
        draws = {
            "no_draw": 0,
            "draw25": lanes[0],
            "draw50": lanes[0] + lanes[2],
            "draw75": n - lanes[3],
        }.get(mode, n)
        if row["draws"] != draws:
            raise ValueError(f"{label}: incorrect number of draws")
        verts = row["vertices"]
        if not draws <= verts <= cap["vertices"] or (not draws and verts):
            raise ValueError(f"{label}: invalid vertex count")
        full = short_run or mode in ("full", "profile")
        if full and verts != cap["vertices"]:
            raise ValueError(f"{label}: full replay lost vertices")
        if blend:
            expected = cap["copy_draws"] if mode == "direct" else 0
            if row["copy_draws"] != cap["copy_draws"]:
                raise ValueError(f"{label}: copy blend coverage changed")
            if row["bypass_draws"] != expected:
                raise ValueError(f"{label}: incorrect blend bypass count")
        if short_run:
            ref = first.setdefault(mode, row)
            stable = STREAM_FIELDS + ["buffer", "attrib"]
            if groups:
                validate_group(row, label)
                stable += GROUP_FIELDS
            if blend:
                stable += ["toggle", "blend_calls"]
            for key in stable:
                if row[key] < 0 or row[key] != ref[key]:
                    raise ValueError(f"{label}: unstable {key}")
            if row["ebo_indices"] > verts or row["ebo_draws"] > draws:
                raise ValueError(f"{label}: invalid EBO coverage")
            if mode == "base" and row["packed_bytes"]:
                raise ValueError(f"{label}: baseline used packed streams")
            if mode == "packed":
                for key in ("ebo_indices", "ebo_draws", "index_cmp_bytes"):
                    if row[key] != first["base"][key]:
                        raise ValueError(f"{label}: packed changed {key}")
        if mode == "tiny" and verts > 3 * n:
            raise ValueError(f"{label}: tiny replay exceeded limit")
        if not 0 <= row["unchanged"] <= row["adjacent"] <= max(0, draws - 1):
            raise ValueError(f"{label}: invalid adjacent count")
        stages = (2, 3, 4) if mode == "profile" else (1, 4)
        if row["peak_stage"] not in stages:
            raise ValueError(f"{label}: unexpected peak stage")
        peak_ok = 0 <= row["peak_us"] <= row["submit_us"]
        if not 1 <= row["peak_at"] <= n or not peak_ok:
            raise ValueError(f"{label}: invalid peak segment")
        if mode == "profile":
            if not 0 <= row["draw_us"] <= row["submit_us"]:
                raise ValueError(f"{label}: invalid draw timing")
        elif row["draw_us"] != -1 or row["draw_cpu_us"] != -1:
            raise ValueError(f"{label}: unexpected per-draw timing")
        a, b = row["submit_cpu_us"], row["finish_cpu_us"]
        if min(a, b) >= 0 and row["cpu_us"] != a + b:
            raise ValueError(f"{label}: CPU times do not add up")
    if blend or groups:
        return
    if streams:
        if first["packed"]["packed_bytes"] != first["indexed"]["packed_bytes"]:
            raise ValueError("indexed replay changed packed streams")
        return
    for mode, weight in zip(VARIANTS[:3], (3, 2, 1), strict=True):
        for offset in range(0, len(runs), 4 * SLOTS):
            batch = runs[offset : offset + 4 * SLOTS]
            total = sum(r["vertices"] for r in batch if r["mode"] == mode)
            if total != cap["vertices"] * weight:
                raise ValueError(f"{mode}: unbalanced vertex coverage")


def validate_group(row, label):
    """Bound only grouped work. Index buffers may still be warming up."""
    n, indices, size = (row[k] for k in GROUP_FIELDS)
    if not (
        0 <= n <= row["draws"]
        and (row["mode"] != "separate" or not n)
        and 128 * n <= indices <= min(65536 * n, row["vertices"])
        and 8 * n <= size <= 8192 * n
        and size % 4 == 0
    ):
        raise ValueError(f"{label}: invalid grouped stream coverage")


def paired(rows, mode, field):
    """Return per-sample savings in microseconds, omitting unavailable CPU."""
    values = []
    for i, row in enumerate(rows):
        if row["mode"] != mode:
            continue
        left, right = rows[i - 1][field], rows[i + 1][field]
        if min(left, row[field], right) >= 0:
            values.append((left + right) / 2 - row[field])
    return values


def ms(values):
    """Format a median time without counting missing CPU samples as zero."""
    return f"{median(values) / 1000:.3f}" if values else "n/a"


def incremental(rows, field):
    """Compare indexed and packed tests after local drift correction."""
    values = []
    for start in range(0, len(rows), STREAM_SLOTS):
        for offset in (0, 4, 8):
            i = start + offset
            block = rows[i : i + 5]
            a = paired(block, "packed", field)
            b = paired(block, "indexed", field)
            if a and b:
                values.append(b[0] - a[0])
    return values


def report(rows):
    """Print robust paired comparisons and the five slowest replay samples."""
    baseline = rows[0]["mode"]
    streams = baseline == "base"
    variants = STREAM_VARIANTS if streams else VARIANTS
    if baseline == "blend":
        variants = ("direct",)
    if baseline == "separate":
        variants = ("grouped",)
    full = [r for r in rows if r["mode"] == baseline]
    print(f"{len(rows)} timed replays, {full[0]['draws']} draws in {baseline}")
    print("Medians (ms), positive savings = mean of neighbors minus test")
    print("mode      wall   saved_wall  saved_submit  saved_finish  saved_cpu"
          "  wins  faster_than_both  cpu_wins")
    print(f"{baseline:<9}", ms([r["wall_us"] for r in full]))
    for mode in variants:
        wall = ms([r["wall_us"] for r in rows if r["mode"] == mode])
        keys = ("wall_us", "submit_us", "finish_us", "cpu_us")
        savings = [paired(rows, mode, k) for k in keys]
        wins = sum(v > 0 for v in savings[0])
        both = sum(
            r["wall_us"] < min(rows[i - 1]["wall_us"], rows[i + 1]["wall_us"])
            for i, r in enumerate(rows)
            if r["mode"] == mode
        )
        print(
            f"{mode:<9} {wall:>6}",
            *(f"{ms(v):>11}" for v in savings),
            f"{wins}/{len(savings[0])}  {both}/{len(savings[0])}",
            f"{sum(v > 0 for v in savings[3])}/{len(savings[3])}",
        )
    drift = [
        abs(rows[i - 1]["wall_us"] - rows[i + 1]["wall_us"])
        for i, r in enumerate(rows)
        if r["mode"] != baseline
    ]
    print("Baseline spread (ms), median", ms(drift), "max", max(drift) / 1000)
    if baseline == "blend":
        for r in rows[:2]:
            print(
                r["mode"], f"copy {r['copy_draws']}/{r['draws']}",
                f"bypassed {r['bypass_draws']}",
                f"blend calls {r['blend_calls']} toggles {r['toggle']}",
            )
        if not rows[0]["copy_draws"]:
            print("No eligible draws. This run measures control noise only.")
    profile = [r for r in rows if r["mode"] == "profile"]
    if profile:
        print(
            "Profile median glDraw wall/cpu (ms, includes sampling cost):",
            ms([r["draw_us"] for r in profile]),
            ms([r["draw_cpu_us"] for r in profile if r["draw_cpu_us"] >= 0]),
        )
    if streams or baseline == "separate":
        for mode in (baseline, *variants):
            group = [r for r in rows if r["mode"] == mode]
            r = group[0]
            checked = median(s["check_bytes"] for s in group)
            print(
                mode, f"packed {r['packed_bytes']} B",
                f"EBO {r['ebo_draws']} draws, {r['ebo_indices']} indices",
                f"index checks {r['index_cmp_bytes']} B",
                f"VBO+texture checks {checked} B",
                f"binds {r['buffer']} attrib {r['attrib']}",
            )
    if baseline == "separate":
        r = rows[1]
        print(
            f"Grouped {r['group_draws']}/{r['draws']} draws,",
            f"{r['group_indices']} indices, {r['group_bytes']} B",
        )
        if not r["group_draws"]:
            print("No eligible draws. This run measures control noise only.")
    if streams:
        for key in ("wall_us", "cpu_us"):
            delta = incremental(rows, key)
            wins = sum(v > 0 for v in delta)
            print(
                f"Indexed over packed, {key[:-3]} saved (ms):",
                ms(delta),
                f"wins {wins}/{len(delta)}",
            )
    print("Slowest samples (us), wall/cpu; -1 unavailable")
    for r in sorted(rows, key=lambda x: -x["wall_us"])[:5]:
        print(
            f"{r['iteration']}.{r['slot']} {r['mode']}",
            f"submit {r['submit_us']}/{r['submit_cpu_us']}",
            f"finish {r['finish_us']}/{r['finish_cpu_us']}",
            f"{STAGES[r['peak_stage']]}@{r['peak_at']}",
            f"{r['peak_us']}/{r['peak_cpu_us']}",
            f"guest {r['guest_cpu_us']} svc {r['svcs']} mix {r['mixes']}",
            f"probe {r['probe_cpu_us']} check_bytes {r['check_bytes']}",
        )


def main():
    """Run the interleaved replay report from the command line."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    args = parser.parse_args()
    try:
        report(read(args.csv))
    except (ValueError, OSError, csv.Error) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
