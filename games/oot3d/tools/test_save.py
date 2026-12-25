#!/usr/bin/env python3
"""Clone an OoT3D save slot so it loads into another scene, for 808 test runs.

The game picks the spawn from the saved scene (0x7E): a dungeon scene starts at
that dungeon's entrance; any other scene starts a child in Link's house, and an
adult in the Temple of Time unless the scene is Link's house. Only the scene,
the age and the hearts change; story flags and items stay as in the base save.
"""

import argparse
import struct
from pathlib import Path

SIZE = 0x14DC
CHECKSUM = 0x14D8
MAGIC = b"ZELDAZ"

# name: (scene, adult). Scene numbers follow the original game.
SCENES = {
    "deku_tree": (0x00, False),
    "dodongos_cavern": (0x01, False),
    "jabu_jabu": (0x02, False),
    "forest_temple": (0x03, True),
    "fire_temple": (0x04, True),
    "water_temple": (0x05, True),
    "spirit_temple": (0x06, True),
    "shadow_temple": (0x07, True),
    "bottom_of_the_well": (0x08, False),
    "ice_cavern": (0x09, True),
    "ganons_castle": (0x0D, True),
    "temple_of_time": (0x51, True),
}


def crc16(data: bytes) -> int:
    """CRC-16/ARC, as the game's save check computes it."""
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def checksum(save: bytes) -> int:
    """Checksum of a save with its own checksum field taken as zero."""
    data = bytearray(save)
    data[CHECKSUM : CHECKSUM + 2] = b"\0\0"
    return crc16(data)


def make(base: bytes, scene: int, adult: bool, hearts: int = 10) -> bytes:
    """Returns base respawning in scene at the given age, with full hearts.

    Raises:
        ValueError: base is not a valid save slot.
    """
    if len(base) != SIZE or base[0x30:0x36] != MAGIC:
        raise ValueError("not an OoT3D save slot")
    if struct.unpack_from("<H", base, CHECKSUM)[0] != checksum(base):
        raise ValueError("base save checksum mismatch")
    data = bytearray(base)
    struct.pack_into("<H", data, 0x7E, scene)
    struct.pack_into("<i", data, 0x04, 0 if adult else 1)
    struct.pack_into("<hh", data, 0x42, hearts * 16, hearts * 16)
    struct.pack_into("<H", data, CHECKSUM, checksum(data))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path, help="a save00.bin or save01.bin")
    parser.add_argument("output", type=Path)
    parser.add_argument("scene", choices=sorted(SCENES))
    args = parser.parse_args()
    scene, adult = SCENES[args.scene]
    args.output.write_bytes(make(args.base.read_bytes(), scene, adult))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
