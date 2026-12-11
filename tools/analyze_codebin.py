#!/usr/bin/env python3
"""Static analyzer: code.bin + exheader.bin -> oot3d.reloc / oot3d.patch.

Milestone M1 (SPEC.md section 4). The layout stage works today; every
analysis stage that is not implemented yet raises instead of emitting an
empty table, so a partial run can never be mistaken for a clean result.

Usage:
    analyze_codebin.py --game DIR --output DIR
"""

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from extract_cia import code_layout  # noqa: E402
from patch_format import ORIG_IMAGE_BASE  # noqa: E402


def load_image(game: Path) -> tuple[dict, bytes]:
    """Returns the exheader layout and code.bin, checked against each other."""
    layout = code_layout((game / "exheader.bin").read_bytes())
    code = (game / "code.bin").read_bytes()
    if layout["text"]["address"] != ORIG_IMAGE_BASE:
        raise SystemExit(f"unexpected .text base {layout['text']['address']}")
    pages = sum(layout[name]["pages"] for name in ("text", "rodata", "data"))
    if len(code) != pages * 0x1000:
        raise SystemExit(
            f"code.bin is {len(code)} bytes; exheader declares {pages} pages"
        )
    cursor = ORIG_IMAGE_BASE
    for name in ("text", "rodata", "data"):
        if layout[name]["address"] != cursor:
            raise SystemExit(f".{name} is not contiguous with its predecessor")
        cursor += layout[name]["pages"] * 0x1000
    return layout, code


def classify_regions(layout: dict, code: bytes):
    """Splits .text into instructions and literal pools (recursive descent)."""
    raise NotImplementedError("M1: recursive-descent disassembly")


def find_patches(layout: dict, code: bytes, regions):
    """SVC wrappers, inline SVCs and MRC p15,0,Rd,c13,c0,3 with LR liveness."""
    raise NotImplementedError("M1: SVC / TLS patch discovery")


def find_relocations(layout: dict, code: bytes, regions):
    """In-image absolute pointers and 0x1FF80000/0x1FF81000 references."""
    raise NotImplementedError("M1: relocation discovery")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument(
        "--layout-only",
        action="store_true",
        help="Verify and print the image layout without analysis.",
    )
    args = parser.parse_args(argv)
    layout, code = load_image(args.game)
    if args.layout_only:
        print(json.dumps(layout, indent=2))
        return 0
    regions = classify_regions(layout, code)
    patches = find_patches(layout, code, regions)
    relocations = find_relocations(layout, code, regions)
    raise NotImplementedError(
        f"M1: write {len(patches)} patches / {len(relocations)} relocations"
    )


if __name__ == "__main__":
    sys.exit(main())
