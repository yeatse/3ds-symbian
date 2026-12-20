#!/usr/bin/env python3
"""Align 808 rendering stalls with perf.csv and optional legacy wake probes."""

import argparse
import bisect
import collections
import csv
import dataclasses
from pathlib import Path
import struct
import sys


RECORD = struct.Struct("<HHIII")
SYNC = 0x5301
MASK = 0xFFFFFFFF
NAMES = {
    1: "start", 2: "stop", 3: "normal", 4: "lower", 5: "vblank",
    6: "vblank.lock", 7: "guest.wake", 8: "gpu.wake", 10: "list",
    11: "gsp.lock", 12: "gsp.raise", 13: "gsp.unlock", 14: "egl.swap",
    15: "poll", 16: "gl.draw", 17: "log.write", 20: "gl.constants",
    21: "gl.bones", 22: "gl.normals", 23: "gl.composed",
    24: "gl.composed_normals", 25: "gl.tev", 26: "gl.fog", 27: "gl.other",
    28: "gl.link", 29: "gl.link_status", 30: "gl.reflect",
    31: "gl.first_check", 32: "gl.palette", 33: "gl.constants",
}
PROBES = ("normal", "lower", "vblank")


@dataclasses.dataclass(frozen=True)
class Event:
    """Interval in milliseconds on the perf.csv clock, including session ID."""

    name: str
    start: float
    end: float
    detail: int = 0
    cpu_max: float | None = None
    session: int = 0
    program: int | None = None

    @property
    def ms(self):
        return self.end - self.start


def decode(data):
    """Decode complete blocks. Each block ends with its own clock anchor."""
    pending, events, warnings = [], [], []
    session = 0
    active = False
    remainder = len(data) % RECORD.size
    for k, detail, a, b, aux in RECORD.iter_unpack(data[:len(data) - remainder]):
        if k != SYNC:
            if k not in NAMES:
                raise ValueError(f"unknown stall record {k:#x}")
            pending.append((k, detail, a, b, aux))
            continue
        if not aux:
            raise ValueError("zero clock frequency")
        if detail:
            warnings.append(f"{b} ms: lost {detail} records")
        scale = 1000 / aux
        for tag, arg, start, end, value in pending:
            if tag == 1:
                session += 1
                active = True
                # 0.4.105 retired both timer threads. An older capture with
                # neither thread running still advertises a nonzero period.
                if (arg, value) != (0, 0) and arg != 3:
                    warnings.append(f"session {session}: incomplete probes (flags={arg})")
                continue
            if not active:
                raise ValueError("missing trace start")
            if tag == 2:
                active = False
                continue
            name = NAMES[tag]
            finish = b - ((a - end) & MASK) * scale
            elapsed = ((end - start) & MASK) * scale
            begin = finish - elapsed
            cpu = None
            if name in PROBES:
                # Begin at the requested wake deadline. Intentional sleep
                # and VBlank's optional hold are not dispatch delay.
                begin = min(finish, begin + value / 1000)
            elif tag == 7:
                if ((value - start) & MASK) > ((end - start) & MASK):
                    raise ValueError("guest wake outside signal/lock interval")
                wake = begin + ((value - start) & MASK) * scale
                events.append(Event("guest.relock", wake, finish, arg, None, session))
                finish = wake
            elif value != MASK:
                cpu = value / 1000
            program = None
            if tag in (32, 33):
                program = arg >> 7 if arg >> 7 < 511 else None
                arg = (arg & 127) * 16
            events.append(Event(name, begin, finish, arg, cpu, session, program))
        pending.clear()
    if remainder or pending:
        warnings.append(f"incomplete tail ({len(pending) * RECORD.size + remainder} bytes)")
    if active:
        warnings.append("no final stop marker; the last buffered calls may be missing")
    if not session:
        raise ValueError("no complete stall trace session")
    events.sort(key=lambda e: e.end)
    return events, warnings


class Witnesses:
    """Index observed timer runs and their requested deadline overruns."""

    def __init__(self, events):
        self.groups = collections.defaultdict(list)
        for e in events:
            if e.name in PROBES:
                self.groups[e.session, e.name].append(e)
        for samples in self.groups.values():
            samples.sort(key=lambda e: e.end)

    def check(self, e, name):
        """Return interior wake count and longest overlapping late interval."""
        samples = self.groups[e.session, name]
        i = bisect.bisect_left(samples, e.start, key=lambda p: p.end)
        hits, overlap = 0, 0.0
        for j in range(i, len(samples)):
            p = samples[j]
            if p.start >= e.end:
                break
            # Reject edge hits, including rounding between adjacent Syncs.
            hits += e.start + 1 < p.end < e.end - 1
            overlap = max(overlap, min(e.end, p.end) - max(e.start, p.start))
        return hits, overlap

    def evidence(self, e):
        """Report observations, never infer a kernel wait state from absence."""
        normal, lower, vblank = (self.check(e, k) for k in PROBES)
        late = normal[1] >= max(4, e.ms * 0.5)
        if lower[0] and late:
            label = "mixed"
        elif lower[0]:
            label = "lower-ran"
        elif late:
            label = "normal-late"
        else:
            label = "unclear"
        return label, normal, lower, vblank


def perf_windows(path):
    """Index CSV rows by the actual interval, preserving recording gaps."""
    if not path.exists():
        return []
    with path.open(newline="") as f:
        windows = []
        for row in csv.DictReader(f):
            duration = int(row["sec_ms"])
            if duration <= 0:
                continue
            end = int(row["uptime_ms"])
            drawn = int(row["frames"]) - int(row.get("skipped_frames", 0))
            windows.append((end - duration, end, drawn * 1000 / duration))
        return windows


def main(argv=None):
    """Show the slowest calls alongside timer evidence and drawn FPS."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--perf", type=Path, help="default: adjacent perf.csv")
    parser.add_argument("--from", dest="start", type=float, default=0, help="uptime seconds")
    parser.add_argument("--to", type=float, default=float("inf"), help="uptime seconds")
    parser.add_argument("--min-ms", type=float, default=8)
    parser.add_argument("--limit", type=int, default=30)
    args = parser.parse_args(argv)
    events, warnings = decode(args.trace.read_bytes())
    for message in warnings:
        print(f"warning: {message}", file=sys.stderr)
    windows = perf_windows(args.perf or args.trace.with_name("perf.csv"))
    probes = any(e.name in PROBES for e in events)
    witnesses = Witnesses(events) if probes else None
    findings = [e for e in events if e.name not in PROBES and e.ms >= args.min_ms
                and args.start * 1000 <= e.end < args.to * 1000]
    print("site                   count  max_ms" +
          ("  lower-ran  normal-late  mixed  unclear" if probes else ""))
    for name in sorted({e.name for e in findings}):
        group = [e for e in findings if e.name == name]
        summary = f"{name:22} {len(group):5} {max(e.ms for e in group):7.1f}"
        if witnesses:
            counts = collections.Counter(witnesses.evidence(e)[0] for e in group)
            summary += (f" {counts['lower-ran']:10} {counts['normal-late']:12}"
                        f" {counts['mixed']:6} {counts['unclear']:8}")
        print(summary)
    print("end_s    site                  arg    ms  cpu<= " +
          (" normal low  delay_ms(N/L/V)  fps evidence" if probes else "  fps"))
    for e in sorted(findings, key=lambda e: -e.ms)[:args.limit]:
        cpu = "-" if e.cpu_max is None else f"{e.cpu_max:.2f}"
        fps = next((f"{v:.1f}" for lo, hi, v in windows if lo < e.end <= hi), "-")
        program = "" if e.program is None else f" program={e.program}"
        extra = f" {fps:>4}"
        if witnesses:
            label, normal, low, vb = witnesses.evidence(e)
            delay = "/".join(f"{p[1]:.1f}" for p in (normal, low, vb))
            extra = f" {normal[0]:5} {low[0]:3} {delay:>16} {fps:>4} {label}"
        print(f"{e.end/1000:8.3f} {e.name:20} {e.detail:5} {e.ms:5.1f} {cpu:6}{extra}{program}")
    print("Intervals overlap. CPU is an upper bound." +
          (" Timer delay includes wakeup jitter." if probes else ""))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
