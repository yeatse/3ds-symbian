#!/usr/bin/env python3
"""Incremental runtime build for the emulator loop.

`symbian app build` always compiles a second clean tree to prove that the
output is reproducible. This rebuilds only the primary tree it left behind and
writes the same oot3d.exe, with the heap limit the phone package gets.
Deliverables still use `symbian app build` and scripts/phone_build.sh.

Run with the Symbian CLI's Python (scripts/emu.sh build does).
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
    runtime = Path(__file__).resolve().parents[1] / "runtime"
    output = runtime / ".symbian/build"
    tree = output / "cmake"
    if not (tree / "build.ninja").is_file():
        print("run `symbian app build` once first", file=sys.stderr)
        return 1
    built = subprocess.run(
        ["cmake", "--build", str(tree), "--target", "oot3d", "-j", "6"],
        capture_output=True,
        text=True,
    )
    if built.returncode:
        print(built.stdout[-8000:], built.stderr[-2000:], file=sys.stderr)
        return built.returncode
    libraries = re.search(
        r"build oot3d\.elf:.*?LINK_LIBRARIES = ([^\n]*)",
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
    project = tomllib.loads((runtime / "symbian.toml").read_text())["project"]
    elf = (tree / "oot3d.elf").read_bytes()
    image = convert_imported_executable(
        elf,
        [path.read_bytes() for path in proxies],
        project["uid3"],
        _process_capabilities(project["capabilities"]),
    )
    (output / "oot3d.elf").write_bytes(elf)
    (output / "oot3d.exe").write_bytes(phone_heap.stage(image))
    return 0


if __name__ == "__main__":
    sys.exit(main())
