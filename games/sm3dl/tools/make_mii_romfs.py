#!/usr/bin/env python3
"""Turns Azahar's open source stand-in for the system's Mii data into a file.

The game stops when title 0004009B00010202 is missing. Azahar ships a free
replacement as a C array (GPLv2, externals/open_source_archives/include/
mii.app.romfs.h); the RomFS dumped from one's own console works as well.
"""

import argparse
import re
from pathlib import Path

LEVEL3_HEADER_SIZE = 0x28


def parse_c_array(text: str) -> bytes:
    """Returns the bytes of the only array initialiser in `text`."""
    body = text[text.index("{") + 1 : text.rindex("}")]
    return bytes(int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\d+", body))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    data = parse_c_array(args.header.read_text())
    if int.from_bytes(data[:4], "little") != LEVEL3_HEADER_SIZE:
        raise SystemExit("not a RomFS level 3 image")
    args.output.write_bytes(data)
    print(f"{args.output}: {len(data)} bytes")


if __name__ == "__main__":
    main()
