#!/usr/bin/env python3
"""Merge program lists into the one that ships with the game data.

With collect_programs=1 the runtime writes every program a session draws to
programs.bin. This joins several of those files into sm3dl/programs.bin, which
the phone links from: at startup what the title needs, and each stage's while the
game loads it. Programs found in more files come first.

The list is made from the game's shaders: keep it with the game data, never in
the repository.
"""

import argparse
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

MAGIC = b"GLW5"
SHIPPED_BUILD = b"collected"
STATE_SIZE = 182
KEY_SIZE = 128  # the program is the word at 16
MATERIAL_SIZE = 16
# Limits of runtime/src/gpu/program_warmup.h.
MAX_PROGRAMS = 1200
MAX_KEYS = 4096
MAX_USES = 32768
MAX_BYTES = 6 * 1024 * 1024


def checksum(data: bytes) -> int:
    """Return the FNV-1a hash the runtime checks."""
    h = 2166136261
    for b in data:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h


@dataclass
class ProgramList:
    """Programs as (vertex, fragment, flags, state), and what the keys say."""

    programs: list[tuple[bytes, bytes, int, bytes]]
    generator: int = 0
    # Each key with its data around the place of its program in the list.
    keys: list[tuple[bytes, int, bytes]] = field(default_factory=list)
    materials: list[bytes] = field(default_factory=list)
    # The stages that draw programs, as (stage, place of the program).
    uses: list[tuple[int, int]] = field(default_factory=list)


def decode(data: bytes) -> ProgramList:
    """Return the contents of a file."""
    if data[:4] != MAGIC or checksum(data[:-4]) != struct.unpack("<I", data[-4:])[0]:
        raise ValueError("not a program list, or damaged")
    at = data.index(b"\0", 4) + 1

    def take(size: int) -> bytes:
        nonlocal at
        at += size
        return data[at - size : at]

    def word() -> int:
        return struct.unpack("<I", take(4))[0]

    stages = [take(word()) for _ in range(word())]
    programs = []
    for _ in range(word()):
        vertex, fragment, flags = word(), word(), word()
        programs.append((stages[vertex], stages[fragment], flags, take(STATE_SIZE)))
    generator = word()
    keys = [(take(16), word(), take(KEY_SIZE - 20)) for _ in range(word())]
    materials = [take(MATERIAL_SIZE) for _ in range(word())]
    uses = [(word(), word()) for _ in range(word())]
    if at + 4 != len(data):
        raise ValueError("trailing data")
    return ProgramList(programs, generator, keys, materials, uses)


def encode(merged: ProgramList, build: bytes) -> bytes:
    """Return the file for a list, storing equal stages once."""
    index: dict[bytes, int] = {}
    table = b""
    for vertex, fragment, flags, state in merged.programs:
        ids = [index.setdefault(text, len(index)) for text in (vertex, fragment)]
        table += struct.pack("<3I", *ids, flags) + state
    out = MAGIC + build + b"\0" + struct.pack("<I", len(index))
    out += b"".join(struct.pack("<I", len(text)) + text for text in index)
    out += struct.pack("<I", len(merged.programs)) + table
    out += struct.pack("<2I", merged.generator, len(merged.keys))
    out += b"".join(a + struct.pack("<I", place) + b for a, place, b in merged.keys)
    out += struct.pack("<I", len(merged.materials)) + b"".join(merged.materials)
    out += struct.pack("<I", len(merged.uses))
    out += b"".join(struct.pack("<2I", *use) for use in merged.uses)
    return out + struct.pack("<I", checksum(out))


def merge(lists: list[ProgramList]) -> ProgramList:
    """Return each program once, those in more lists first."""
    if len({one.generator for one in lists}) != 1:
        raise ValueError("lists of different shader generators")
    states: dict[tuple, bytes] = {}
    uses: dict[tuple, int] = {}
    for one in lists:
        for key in {p[:3]: None for p in one.programs}:
            uses[key] = uses.get(key, 0) + 1
        for *key, state in one.programs:
            states.setdefault(tuple(key), state)
    order = sorted(states, key=lambda key: -uses[key])  # stable
    place = {key: i for i, key in enumerate(order)}
    keys: dict[bytes, tuple[bytes, int, bytes]] = {}
    materials: dict[bytes, bytes] = {}
    for one in lists:
        for head, at, rest in one.keys:
            entry = (head, place[one.programs[at][:3]], rest)
            if keys.setdefault(head[:8], entry) != entry:
                raise ValueError(f"key {head[:8].hex()} selects two programs")
        for material in one.materials:
            if materials.setdefault(material[:8], material) != material:
                raise ValueError(f"material {material[:8].hex()} has two outputs")
    stages = {(stage, place[one.programs[at][:3]]): None for one in lists for stage, at in one.uses}
    return ProgramList([(*key, states[key]) for key in order], lists[0].generator,
                       list(keys.values()), list(materials.values()), list(stages))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", type=Path)
    parser.add_argument("inputs", type=Path, nargs="+")
    args = parser.parse_args()
    merged = merge([decode(path.read_bytes()) for path in args.inputs])
    data = encode(merged, SHIPPED_BUILD)
    counts = (f"{len(merged.programs)} programs, {len(merged.keys)} keys, "
              f"{len({stage for stage, _ in merged.uses})} stages, {len(data)} bytes")
    if (len(merged.programs) > MAX_PROGRAMS or len(data) > MAX_BYTES
            or max(len(merged.keys), len(merged.materials)) > MAX_KEYS
            or len(merged.uses) > MAX_USES):
        print(f"{counts}: too many", file=sys.stderr)
        return 1
    args.output.write_bytes(data)
    print(counts)
    return 0


if __name__ == "__main__":
    sys.exit(main())
