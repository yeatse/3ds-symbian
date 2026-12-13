#!/usr/bin/env python3
"""Build private GPU preflight inputs from paired runtime dumps."""

import argparse
import hashlib
import json
import re
from pathlib import Path


def collect(directories):
    """Preserve current cases first and merge identical historical pairs."""
    seen = set()
    for group, root in enumerate(directories):
        stems = {p.stem for p in root.glob("*.vert")}
        if not stems or stems != {p.stem for p in root.glob("*.frag")}:
            raise ValueError(f"Empty or incomplete shader corpus in {root}")
        for stem in sorted(stems):
            vs, fs = (root.joinpath(stem + ext).read_text()
                      for ext in (".vert", ".frag"))
            digest = hashlib.sha256((vs + "\0" + fs).encode()).hexdigest()
            if digest in seen:
                continue
            seen.add(digest)
            yield dict(id=len(seen), key=stem, sha256=digest,
                       current=group == 0, vs_bytes=len(vs), fs_bytes=len(fs),
                       branches=vs.count("if ("),
                       indexed=len(re.findall(r"c\[\d+ \+ a", vs)),
                       attributes=vs.count("attribute ")), vs, fs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("inputs", type=Path, nargs="+")
    args = parser.parse_args()
    root = Path.home() / "Developer/oot3d-local"
    if not args.output.resolve().is_relative_to(root.resolve()):
        parser.error("Use the private local assets directory")
    rows = list(collect(args.inputs))
    if len(rows) > 1024:
        parser.error("Too many cases")
    with (args.output / "cases.h").open("w") as header:
        print("static const Case cases[] = {", file=header)
        for meta, vs, fs in rows:
            print("{%d,%d,%s,%s}," % (
                meta["id"], meta["current"], json.dumps(vs), json.dumps(fs)
            ), file=header)
        print("};", file=header)
    (args.output / "manifest.json").write_text(
        json.dumps([r[0] for r in rows], indent=2))
    print(len(rows), "pairs")


if __name__ == "__main__":
    main()
