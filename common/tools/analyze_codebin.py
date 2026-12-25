#!/usr/bin/env python3
"""Static analyzer: code.bin + exheader.bin -> <game>.reloc / <game>.patch.

Rules: docs/architecture.md. Exits non-zero when any SVC or MRC site
could not be given a patch; the report lists those sites.

Usage:
    analyze_codebin.py --game DIR --output DIR

The game's name comes from the reviewed words that match the image.
"""

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from codebin.decode import Decoder  # noqa: E402
from codebin.descent import disassemble  # noqa: E402
from codebin.findings import (  # noqa: E402
    Findings,
    find_patches,
    find_relocations,
    find_undecoded_sites,
)
from codebin import reviewed  # noqa: E402
from codebin.liveness import lr_live_out  # noqa: E402
from codebin.report import render  # noqa: E402
from extract_cia import code_layout  # noqa: E402
from patch_format import ORIG_IMAGE_BASE, write_patch, write_reloc  # noqa: E402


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


def analyze(layout: dict, code: bytes):
    """Runs every stage; returns (image_end, disassembly, findings)."""
    image_end = layout["image_end"]
    text = layout["text"]
    decoder = Decoder(code, ORIG_IMAGE_BASE)
    data_ranges = [
        (
            layout[name]["address"],
            layout[name]["address"] + layout[name]["size"],
        )
        for name in ("rodata", "data")
    ]
    dis = disassemble(
        decoder,
        text["address"],
        text["address"] + text["size"],
        ORIG_IMAGE_BASE,
        data_ranges,
    )
    live = lr_live_out(dis)
    found = Findings()
    find_patches(dis, live, found, reviewed.for_image(code).late_rules)
    find_relocations(dis, layout, code, image_end, found)
    find_undecoded_sites(dis, code, found)
    return image_end, dis, found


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
    name = reviewed.for_image(code).game
    if not name:
        raise SystemExit("no game in games/ has reviewed words for this code.bin")
    image_end, dis, found = analyze(layout, code)
    args.output.mkdir(parents=True, exist_ok=True)
    write_reloc(args.output / f"{name}.reloc", image_end, found.relocations)
    write_patch(args.output / f"{name}.patch", found.patches)
    relocated = {ORIG_IMAGE_BASE + r.img_offset for r in found.relocations}
    rows = ["addr\tvalue\tregion\tconfidence\trelocated\treason"]
    rows += [
        f"{p.addr:#010x}\t{p.value:#010x}\t{p.region}\t{p.confidence}\t"
        f"{int(p.addr in relocated)}\t{p.reason}"
        for p in found.pointers
    ]
    (args.output / "pointers.tsv").write_text("\n".join(rows) + "\n")
    report = render(layout, image_end, dis, found)
    (args.output / "analysis_report.txt").write_text(report)
    print(report, end="")
    unhandled = [
        s for s in found.svc_sites + found.mrc_sites if s.patch is None
    ]
    return 1 if unhandled else 0


if __name__ == "__main__":
    sys.exit(main())
