#!/usr/bin/env python3
"""Names the code addresses in a crash report from E:\\sm3dl\\fatal.txt.

The runtime writes exe addresses as offsets from its code base (`h:`) and
guest addresses as original image addresses (`g:`). Exe offsets resolve against
the ELF of the same build, anchored on the reported address of WatchFaults.
"""

import argparse
import bisect
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpu_profile  # noqa: E402

ANCHOR = re.compile(r"WatchFaults at h:([0-9a-f]+)")
ENTRY = re.compile(r"^ \+([0-9a-f]{3}) h:([0-9a-f]+)$")


def code_base(report, symbols):
    """Returns the ELF address of exe offset 0, from the WatchFaults anchor."""
    m = ANCHOR.search(report)
    if not m:
        raise ValueError("report has no WatchFaults anchor")
    for address, _, name in symbols:
        if name == "sm3dl::WatchFaults()":
            return address - (int(m.group(1), 16) & ~1)
    raise ValueError("ELF has no sm3dl::WatchFaults()")


def name_of(symbols, address):
    """Returns 'name+0xoff' for the text symbol holding `address`, or None."""
    i = bisect.bisect_right([s[0] for s in symbols], address) - 1
    if i < 0:
        return None
    start, size, name = symbols[i]
    if size and address >= start + size:
        return None
    return f"{name}+0x{address - start:x}"


def annotate(report, symbols):
    """Appends the symbol to every `h:` line of the report."""
    base = code_base(report, symbols)
    lines = []
    for line in report.splitlines():
        m = ENTRY.match(line)
        if m:
            name = name_of(symbols, base + (int(m.group(2), 16) & ~1))
            if name:
                line += f"  {name}"
        lines.append(line)
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("report", type=Path, help="fatal.txt")
    parser.add_argument("--elf", type=Path, required=True, help="sm3dl.elf of the same build")
    args = parser.parse_args()
    symbols = cpu_profile.load_symbols(args.elf)
    sys.stdout.write(annotate(args.report.read_text(errors="replace"), symbols))


if __name__ == "__main__":
    main()
