#!/usr/bin/env python3
"""Merge program lists into the one that ships with the game data.

With collect_programs=1 the runtime writes every program a session draws to
programs.bin. This joins several of those files into sm3dl/programs.bin, which
the phone links at startup as far as its memory allows. The programs of the first
file come first, then those found in more files.

The list is made from the game's shaders: keep it with the game data, never in
the repository.
"""

import argparse
import struct
import sys
from pathlib import Path

MAGIC = b"GLW3"
SHIPPED_BUILD = b"collected"
STATE_SIZE = 182
# Limits of runtime/src/gpu/program_warmup.h.
MAX_PROGRAMS = 1200
MAX_BYTES = 6 * 1024 * 1024


def checksum(data: bytes) -> int:
    """Return the FNV-1a hash the runtime checks."""
    h = 2166136261
    for b in data:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h


def decode(data: bytes) -> list[tuple[bytes, bytes, int, bytes]]:
    """Return (vertex, fragment, flags, state) for each program."""
    if data[:4] != MAGIC or checksum(data[:-4]) != struct.unpack("<I", data[-4:])[0]:
        raise ValueError("not a program list, or damaged")
    at = data.index(b"\0", 4) + 1

    def word() -> int:
        nonlocal at
        at += 4
        return struct.unpack_from("<I", data, at - 4)[0]

    stages = []
    for _ in range(word()):
        size = word()
        stages.append(data[at : at + size])
        at += size
    programs = []
    for _ in range(word()):
        vertex, fragment, flags = word(), word(), word()
        programs.append((stages[vertex], stages[fragment], flags, data[at : at + STATE_SIZE]))
        at += STATE_SIZE
    if at + 4 != len(data):
        raise ValueError("trailing data")
    return programs


def encode(programs: list[tuple[bytes, bytes, int, bytes]], build: bytes) -> bytes:
    """Return the file for `programs`, storing equal stages once."""
    index: dict[bytes, int] = {}
    table = b""
    for vertex, fragment, flags, state in programs:
        ids = [index.setdefault(text, len(index)) for text in (vertex, fragment)]
        table += struct.pack("<3I", *ids, flags) + state
    out = MAGIC + build + b"\0" + struct.pack("<I", len(index))
    out += b"".join(struct.pack("<I", len(text)) + text for text in index)
    out += struct.pack("<I", len(programs)) + table
    return out + struct.pack("<I", checksum(out))


def merge(lists: list[list[tuple[bytes, bytes, int, bytes]]]) -> list:
    """Return each program once: the first list, then those in more lists first."""
    states: dict[tuple, bytes] = {}
    uses: dict[tuple, int] = {}
    for programs in lists:
        for key in {p[:3]: None for p in programs}:
            uses[key] = uses.get(key, 0) + 1
        for *key, state in programs:
            states.setdefault(tuple(key), state)
    first = {p[:3] for p in lists[0]}
    order = sorted(states, key=lambda key: (key not in first, -uses[key]))  # stable
    return [(*key, states[key]) for key in order]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", type=Path)
    parser.add_argument("inputs", type=Path, nargs="+")
    args = parser.parse_args()
    programs = merge([decode(path.read_bytes()) for path in args.inputs])
    data = encode(programs, SHIPPED_BUILD)
    if len(programs) > MAX_PROGRAMS or len(data) > MAX_BYTES:
        print(f"{len(programs)} programs, {len(data)} bytes: too many", file=sys.stderr)
        return 1
    args.output.write_bytes(data)
    print(f"{len(programs)} programs, {len(data)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
