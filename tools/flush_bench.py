#!/usr/bin/env python3
"""Pair complete 0.4.53 flush or 0.4.54 stream windows at similar loads."""

import argparse
import csv
from pathlib import Path
from statistics import median

from gpu_bench import GROUP_FIELDS, validate_group

FLUSH = "early_flush flush_eligible flush_calls flush_us lead_n lead_us".split()
REQUIRED = (
    "sec_ms frames draws verts vb_gap1 vb_gap2 vb_gap3 vb_gap4plus "
    "compiles tex_uploads vbo_upload_bytes ebo_upload_bytes "
    "focus_lost_n unfocused merged_presents long_recheck draw_timing "
    "early_flush flush_eligible flush_calls flush_us lead_n lead_us "
    "list5_samples list5_elapsed_us swap_us gap3_queued_us other_queued_us "
    "gap3_first_n other_first_n probe_cpu_us"
).split()
GROUP_REQUIRED = [k for k in REQUIRED if k not in FLUSH] + GROUP_FIELDS + (
    "group_streams ebo_reuse_bytes draw_peak_stage draw_peak_at "
    "draw_peak_program draw_peak_us long_l2_n long_l2_svcs long_l2_mixes "
    "long_l2_mix_us long_l2_wall_us long_l2_cpu_us"
).split()


def valid_group(r, label):
    """Accept windows without any draws but reject leakage to controls."""
    mode = "grouped" if r["group_streams"] else "separate"
    validate_group(dict(r, mode=mode, vertices=r["verts"]), label)
    stage = r["draw_peak_stage"]
    if not 0 <= stage <= 6 or bool(stage) != bool(r["draw_peak_us"]):
        return False
    if not r["long_l2_n"] and any(
        r[k] for k in GROUP_REQUIRED if k.startswith("long_l2_")
    ):
        return False
    return 0 <= r["list5_samples"] <= r["frames"]


def valid_flush(r):
    """Check the 0.4.53 call and lead-time counters."""
    return (
        0 <= r["lead_n"] <= r["flush_eligible"] <= r["frames"]
        and r["lead_n"] <= r["list5_samples"] <= r["frames"]
        and r["flush_calls"] == r["early_flush"] * r["flush_eligible"]
        and (r["flush_calls"] or not r["flush_us"])
        and (r["lead_n"] or not r["lead_us"])
    )


def read(path):
    """Check the automatic ABBA schedule before filtering any windows."""
    rows = []
    with path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        names = reader.fieldnames or ()
        groups = "group_streams" in names
        required = GROUP_REQUIRED if groups else REQUIRED
        if not set(required).issubset(names):
            raise ValueError("expected a 0.4.53 or 0.4.54 perf.csv")
        for i, row in enumerate(reader):
            if None in row or None in row.values():
                raise ValueError(f"window {i + 1}: wrong column count")
            r = {k: int(row[k]) for k in required}
            frames = r["frames"]
            enabled = r["group_streams" if groups else "early_flush"]
            gaps = sum(
                r[k] for k in ("vb_gap1", "vb_gap2", "vb_gap3", "vb_gap4plus")
            )
            if not (
                frames > 0
                and r["sec_ms"] > 0
                and gaps == frames - (i == 0)
                and enabled == int(i % 4 in (1, 2))
                and r["draw_timing"] == 1
                and r["long_recheck"] == 0
                and (
                    valid_group(r, f"window {i + 1}") if groups else valid_flush(r)
                )
            ):
                raise ValueError(f"window {i + 1}: inconsistent ABBA counters")
            rows.append(r)
    if not rows:
        raise ValueError("empty perf.csv")
    return rows


def matched(block):
    """Keep slow frames and all costs of promoting new stream buffers."""
    if len(block) != 4:
        return False
    groups = "group_streams" in block[0]
    reject = "compiles tex_uploads focus_lost_n unfocused merged_presents".split()
    if not groups:
        reject += ["vbo_upload_bytes", "ebo_upload_bytes"]
    for r in block:
        if any(r[k] for k in reject):
            return False
        if r["list5_samples" if groups else "lead_n"] != r["frames"]:
            return False
        if groups and r["group_streams"] and not r["group_draws"]:
            return False
        if r["other_first_n"] + r["gap3_first_n"] != r["frames"]:
            return False
    limits = (4, 256) if groups else (1, 128)
    for key, limit in zip(("draws", "verts"), limits, strict=True):
        per_frame = [r[key] / r["frames"] for r in block]
        if max(per_frame) - min(per_frame) > limit:
            return False
    return True


def metrics(rows):
    """Use totals, so slow windows contribute their actual duration."""

    def total(k):
        return sum(r[k] for r in rows)

    n = total("frames")
    result = {
        "fps": n * 1000 / total("sec_ms"),
        "gap3_pct": total("vb_gap3") * 100 / n,
        "gap4+_pct": total("vb_gap4plus") * 100 / n,
        "swap_ms": total("swap_us") / n / 1000,
        "queued_ms": (
            total("other_queued_us") + total("gap3_queued_us")
        ) / n / 1000,
        "list5_ms": total("list5_elapsed_us") / n / 1000,
    }
    if "group_streams" in rows[0]:
        for k in GROUP_FIELDS + [
            "ebo_reuse_bytes", "ebo_upload_bytes", "vbo_upload_bytes"
        ]:
            result[k] = total(k) / n
    else:
        result["lead_ms"] = total("lead_us") / n / 1000
        result["flush_ms"] = total("flush_us") / n / 1000
    return result


def report(rows, start=1, end=None):
    """Compare complete original four-window groups, preserving phase."""
    end = len(rows) if end is None else end
    if not 1 <= start <= end <= len(rows):
        raise ValueError("range must use 1-based inclusive window numbers")
    if "group_streams" in rows[0]:
        report_stalls(rows, start, end)
    deltas = []
    for i in range(0, len(rows), 4):
        if i + 1 < start or i + 4 > end:
            continue
        block = rows[i : i + 4]
        if not matched(block):
            continue
        off, on = metrics(block[::3]), metrics(block[1:3])
        deltas.append({k: on[k] - off[k] for k in off})
        probes = [r["probe_cpu_us"] for r in block]
        draws = block[0]["draws"] / block[0]["frames"]
        print(
            f"{i + 1}-{i + 4} draws {draws:.1f} probe {probes} off -> on",
            f"fps {off['fps']:.2f} -> {on['fps']:.2f}",
            f"list5 ms {off['list5_ms']:.2f} -> {on['list5_ms']:.2f}",
        )
    if not deltas:
        print("No comparable ABBA blocks. No performance estimate.")
        return
    print(len(deltas), "matched blocks. Median on minus off")
    for k in deltas[0]:
        print(k, f"{median(d[k] for d in deltas):+.3f}")


def report_stalls(rows, start, end):
    """Show peaks across the full range, including unmatched windows."""
    stages = "none program uniforms texture state attributes draw".split()
    windows = list(enumerate(rows[start - 1 : end], start))
    print("Slowest draw segments per window (us), including unmatched")
    for i, r in sorted(windows, key=lambda pair: -pair[1]["draw_peak_us"])[:5]:
        print(
            i, stages[r["draw_peak_stage"]], r["draw_peak_us"],
            f"at {r['draw_peak_at']} program {r['draw_peak_program']}",
            f"long L2 {r['long_l2_n']} wall/cpu",
            f"{r['long_l2_wall_us']}/{r['long_l2_cpu_us']}",
            f"svc {r['long_l2_svcs']} mixes {r['long_l2_mixes']}",
            f"mix wall {r['long_l2_mix_us']}",
        )


def main():
    """Report matched four-window groups in a full perf log."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--start", type=int, default=1)
    parser.add_argument("--end", type=int)
    args = parser.parse_args()
    try:
        report(read(args.csv), args.start, args.end)
    except (ValueError, OSError, csv.Error) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
