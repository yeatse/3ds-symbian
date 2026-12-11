#!/usr/bin/env python3
"""Collects MISSED_RELOC trap hits from an EKA2L1 log (milestones M2-M4).

Parsing works today and prints unique hits grouped by original PC. Turning
a hit into a relocation entry is not automatic: the trap reports the stale
address that was dereferenced, not the image word that held it. Locating
that word needs the analyzer's data-flow view of the faulting instruction
(see docs/risks.md R5), so the merge stage is still unimplemented.

Usage:
    merge_reloc_hits.py EKA2L1.log [--reloc oot3d.reloc]
"""

import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

HIT = re.compile(
    r"MISSED_RELOC guest_pc=0x(?P<pc>[0-9A-Fa-f]{8}) "
    r"orig_pc=0x(?P<orig_pc>[0-9A-Fa-f]{8}) "
    r"lr=0x(?P<lr>[0-9A-Fa-f]{8}) "
    r"addr=0x(?P<addr>[0-9A-Fa-f]{8}) "
    r"is_write=(?P<kind>[012])"
)
KIND_NAMES = {0: "R", 1: "W", 2: "X"}


def parse(text: str) -> dict[int, set[tuple[int, int]]]:
    """Maps original PC to the set of (stale address, access kind) it touched.

    Kinds follow the trap patch: 0 read, 1 write, 2 instruction fetch.
    """
    hits = defaultdict(set)
    for match in HIT.finditer(text):
        hits[int(match["orig_pc"], 16)].add((int(match["addr"], 16), int(match["kind"])))
    return dict(hits)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("log", type=Path)
    parser.add_argument("--reloc", type=Path)
    args = parser.parse_args(argv)
    hits = parse(args.log.read_text(errors="replace"))
    for orig_pc in sorted(hits):
        accesses = ", ".join(
            f"{KIND_NAMES[kind]}:{addr:#010x}"
            for addr, kind in sorted(hits[orig_pc])
        )
        print(f"{orig_pc:#010x}  {accesses}")
    print(f"{len(hits)} faulting instructions")
    if args.reloc:
        raise NotImplementedError("M2: resolve hits to image words and merge")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
