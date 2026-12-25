#!/usr/bin/env python3
"""Incremental runtime build for the emulator loop.

`symbian app build` always compiles a second clean tree to prove that the
output is reproducible. This rebuilds only the primary tree it left behind and
writes the same executable, with the heap limit the phone package gets.
Deliverables still use `symbian app build` and scripts/phone_build.sh.

Run with the Symbian CLI's Python (scripts/emu.sh GAME build does).

Usage: dev_build.py games/<game>/runtime
"""

import re
import subprocess
import sys
import tomllib
from pathlib import Path

from symbian.e32 import convert_imported_executable
from symbian.toolchain.executable import _process_capabilities

import phone_heap


def main() -> int:
    runtime = Path(sys.argv[1]).resolve()
    project = tomllib.loads((runtime / "symbian.toml").read_text())["project"]
    name = project["name"]
    output = runtime / ".symbian/build"
    tree = output / "cmake"
    if not (tree / "build.ninja").is_file():
        print("run `symbian app build` once first", file=sys.stderr)
        return 1
    built = subprocess.run(
        ["cmake", "--build", str(tree), "--target", name, "-j", "6"],
        capture_output=True,
        text=True,
    )
    if built.returncode:
        print(built.stdout[-8000:], built.stderr[-2000:], file=sys.stderr)
        return built.returncode
    libraries = re.search(
        rf"build {name}\.elf:.*?LINK_LIBRARIES = ([^\n]*)",
        (tree / "build.ninja").read_text(),
        re.S,
    )
    proxies = sorted(
        {
            (tree / item).resolve()
            for item in libraries[1].split()
            if item.endswith(".dso")
        }
    )
    elf = (tree / f"{name}.elf").read_bytes()
    image = convert_imported_executable(
        elf,
        [path.read_bytes() for path in proxies],
        project["uid3"],
        _process_capabilities(project["capabilities"]),
    )
    (output / f"{name}.elf").write_bytes(elf)
    (output / f"{name}.exe").write_bytes(phone_heap.stage(image))
    return 0


if __name__ == "__main__":
    sys.exit(main())
