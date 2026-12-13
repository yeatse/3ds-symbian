#!/usr/bin/env python3
"""Compare runtime GLSL pairs with the private GPU Batch 1 results."""

import argparse
import hashlib
import json
import re
from pathlib import Path

from shader_corpus import collect

BATCH1 = "d89081b20dca1e6eacfa7c63bbc21c49a5c70b5d4913583329f4f2227d97ad94"
STAGES = ("linked", "vertex", "fragment", "link")


def results(rows, log, key="sha256"):
    """Reject missing, duplicate or reordered records before crediting passes."""
    records = iter(
        (k, int(v))
        for k, v in re.findall(
            r"^(total|case|result|failures|complete) (\d+)$", log, re.M
        )
    )

    def expect(key, value):
        if next(records, None) != (key, value):
            raise ValueError(f"Invalid or incomplete batch at {key} {value}")

    expect("total", len(rows))
    states = {}
    for row in rows:
        expect("case", row["id"])
        label, stage = next(records, ("", -1))
        if label != "result" or stage not in range(len(STAGES)):
            raise ValueError(f"Missing result for case {row['id']}")
        states[row[key]] = stage
    expect("failures", sum(bool(v) for v in states.values()))
    expect("complete", len(rows))
    if next(records, None):
        raise ValueError("Unexpected extra batch data")
    return states


def budget(vs, fs):
    """Conservative declaration counts for this generator, before packing."""
    def count(source, qualifier):
        pattern = rf"^{qualifier} \w+ \w+(?:\[(\d+)\])?;"
        return sum(int(n or 1) for n in re.findall(pattern, source, re.M))

    return {
        "attributes": (count(vs, "attribute"), 8),
        "varyings": (count(vs, "varying"), 8),
        "vs_uniform": (count(vs, "uniform"), 128),
        "fs_uniform": (count(fs, "uniform"), 128),
        "textures": (len(re.findall(r"^uniform sampler", fs, re.M)), 8),
    }


def indexed_warning(count):
    """Classify generated source counts, not hardware instruction counts."""
    if count >= 16:
        return "CUSTOM-8 risk (16+ dynamic vec4 reads in GPU Limits)"
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("inputs", type=Path, nargs="+")
    parser.add_argument("--simulator", action="store_true")
    parser.add_argument("--limits", nargs=2, type=Path, metavar=("MANIFEST", "LOG"))
    args = parser.parse_args()
    data = args.manifest.read_bytes()
    if hashlib.sha256(data).hexdigest() != BATCH1:
        parser.error("Expected GPU Batch 1 manifest")
    log = args.log.read_text(errors="replace")
    identity = "POWERVR EKA2L1 7937" if args.simulator else "VideoCore IV HW 7937"
    if identity not in log.splitlines():
        parser.error(f"Expected renderer {identity}")
    print("Renderer", identity)
    rows = json.loads(data)
    try:
        states = results(rows, log)
        if args.limits:
            path, capture = args.limits
            extra = path.read_bytes()
            tag = int(hashlib.sha256(extra).hexdigest()[:7], 16)
            text = capture.read_text(errors="replace")
            required = {identity, f"limits_id {tag}", "PASS 0"}
            if tag != 941559 or not required.issubset(text.splitlines()):
                parser.error("Expected complete GPU Limits 1 on same renderer")
            cases = json.loads(extra)
            measured = results(cases, text, key="id")
            for case in cases[:6]:
                digest = case["sha256"]
                value = measured[case["id"]]
                if states.setdefault(digest, value) != value:
                    parser.error("Conflicting handset results")
        pairs = list(collect(args.inputs))
    except ValueError as exc:
        parser.error(str(exc))
    for row in rows:
        stage = states[row["sha256"]]
        if stage:
            print("Rejected", row["id"], row["key"], STAGES[stage])
    peaks = {}
    flagged = 0
    for row, vs, fs in pairs:
        stage = states.get(row["sha256"])
        warnings = []
        if stage != 0:
            warnings.append("untested" if stage is None else STAGES[stage])
        risk = indexed_warning(row["indexed"])
        if risk:
            warnings.append(risk)
        for name, (used, limit) in budget(vs, fs).items():
            peaks[name] = max(peaks.get(name, 0), used)
            if used > limit:
                warnings.append(f"{name}={used}/{limit}")
        if warnings:
            flagged += 1
            print(row["key"], *warnings, "ifs", row["branches"],
                  "indexed", row["indexed"])
    print("Peak declarations", peaks)
    print(f"{flagged}/{len(pairs)} require review")
    return int(bool(flagged))


if __name__ == "__main__":
    raise SystemExit(main())
