#!/usr/bin/env python3
"""Check trap evidence only. Scene coverage and audio need separate review."""

import argparse
import re
from pathlib import Path


def inspect_run(log: str) -> tuple[int, int]:
    """Return the pad and verified trap base for one complete runtime log."""
    if len(re.findall(r"\b[A-Z0-9]+ runtime start", log)) != 1:
        raise ValueError("expected one runtime start")
    before, run = re.split(r"\b[A-Z0-9]+ runtime start", log)
    backends = re.findall(r"(?:iOS|Desktop) CPU backend: (\w+)", before)
    if not backends or backends[-1] != "dyncom":
        raise ValueError("missing dyncom boot evidence")
    error = re.search(
        r"MISSED_(?:RELOC|TLS)|\bFATAL\b|panic|access violation|"
        r"OOT3D_TRAP (?:malformed|report limit)",
        run,
        re.I,
    )
    if error:
        raise ValueError(error.group())
    markers = re.findall(r"OOT3D_TRAP base=(0x[\da-fA-F]+)", run)
    arms = re.findall(r"OOT3D_TRAP armed base=(0x[\da-fA-F]+)", run)
    pads = re.findall(r"\bloaded .*?pad_mb=(\d+)", run)
    if len(arms) != 1 or len(markers) != 1 or len(pads) != 1:
        raise ValueError("missing or ambiguous trap/load evidence")
    base = int(arms[0], 16)
    if base != int(markers[0], 16):
        raise ValueError("trap base mismatch")
    active = run.split("OOT3D_TRAP armed")[1]
    frames = re.findall(r"\bgsp vblanks=\d+ frames=(\d+)", active)
    if not frames or not int(frames[-1]):
        raise ValueError("no rendered frames after trap armed")
    if len(frames) >= 3 and len(set(frames[-3:])) == 1:
        raise ValueError("rendering stalled at end of log")
    if " gsp vblanks" in active.partition("OOT3D_TRAP disarmed")[2]:
        raise ValueError("trap disarmed during rendering")
    return int(pads[0]), base


def check_runs(logs: list[str]) -> dict[int, int]:
    """Require distinct load bases and all three configured pads."""
    runs = dict(inspect_run(log) for log in logs)
    if len(logs) != 3 or set(runs) != {0, 4, 12}:
        raise ValueError("expected pads 0, 4, 12")
    if len(set(runs.values())) != 3:
        raise ValueError("repeated load base")
    return runs


def main() -> None:
    """Inspect three Mac resident logs, each from a fresh emulator boot."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs=3, type=Path)
    args = parser.parse_args()
    try:
        runs = check_runs([p.read_text(errors="replace") for p in args.logs])
    except ValueError as exc:
        parser.error(str(exc))
    for pad, base in sorted(runs.items()):
        print(f"pad_mb={pad} base={base:#010x}")
    print("Trap logs only. Verify scenes, saves and audio separately.")


if __name__ == "__main__":
    main()
