#!/usr/bin/env python3
"""Checks every shader program of the game against the limits of the 808.

Finds the shader binaries (DVLB) in the given files and folders, also inside
compressed archives (Yaz0, SARC), generates the GLSL that their programs can
turn into and runs gpu_limits.py on it. This covers levels nobody has played.

Usage:
    scan_shaders.py --out DIR [--choices N] CODE_BIN ROMFS...

DIR receives what is derived from the game, so keep it out of the repository.
"""

import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT.parents[1] / "common/tools"))

from gpu_limits import problems  # noqa: E402


def yaz0(data: bytes) -> bytes:
    """Decompresses a Yaz0 stream."""
    size = struct.unpack_from(">I", data, 4)[0]
    out = bytearray()
    at = 16
    while len(out) < size:
        flags = data[at]
        at += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if flags & 0x80 >> bit:
                out.append(data[at])
                at += 1
                continue
            high, low = data[at], data[at + 1]
            at += 2
            count = high >> 4
            if count:
                count += 2
            else:
                count = data[at] + 0x12
                at += 1
            start = len(out) - ((high & 15) << 8 | low) - 1
            for i in range(count):
                out.append(out[start + i])
    return bytes(out)


def sarc(data: bytes) -> list[bytes]:
    """Returns the files of a SARC archive."""
    header = struct.unpack_from("<H", data, 4)[0]
    base = struct.unpack_from("<I", data, 12)[0]
    count = struct.unpack_from("<H", data, header + 6)[0]
    nodes = (struct.unpack_from("<4I", data, header + 12 + 16 * i) for i in range(count))
    return [data[base + start:base + end] for _, _, start, end in nodes]


def binary_at(data: bytes, start: int) -> bytes | None:
    """Cuts out the DVLB at start; None if the magic was a coincidence."""
    count = struct.unpack_from("<I", data, start + 4)[0]
    program = start + 8 + 4 * count
    if not 0 < count < 64 or data[program:program + 4] != b"DVLP":
        return None
    head = struct.unpack_from("<6I", data, program)
    end = program + max(head[2] + 4 * head[3], head[4] + 8 * head[5])
    for offset in struct.unpack_from(f"<{count}I", data, start + 8):
        entry = start + offset
        if data[entry:entry + 4] != b"DVLE":
            return None
        head = struct.unpack_from("<16I", data, entry)
        for table, size in ((6, 20), (8, 8), (10, 8), (12, 8), (14, 1)):
            end = max(end, entry + head[table] + size * head[table + 1])
    return data[start:end]


def binaries(data: bytes, depth: int = 0) -> list[bytes]:
    """Finds the shader binaries in a file or archive."""
    if data[:4] == b"Yaz0":
        data = yaz0(data)
    if data[:4] == b"SARC" and depth < 4:
        return [b for file in sarc(data) for b in binaries(file, depth + 1)]
    found = []
    at = data.find(b"DVLB")
    while at >= 0:
        found.append(binary_at(data, at))
        at = data.find(b"DVLB", at + 4)
    return [b for b in found if b]


def binaries_of(path: Path) -> list[bytes]:
    return binaries(path.read_bytes())


def build(directory: Path) -> Path:
    """Compiles the generator for this computer."""
    gpu = ROOT / "runtime/src/gpu"
    (directory / "GLES2").mkdir()
    (directory / "GLES2/gl2.h").write_text("using GLuint = unsigned int;\n")
    (directory / "e32debug.h").write_text(
        "struct RDebug { static void Printf(const char*,...){} };\n")
    (directory / "runtime.h").write_text(
        "#include <cstdint>\nnamespace ctr {"
        "[[noreturn]] void Fatal(const char*,std::uint32_t); }\n")
    names = ("vshader_trans", "vertex_specializer", "lighting", "fog_table",
             "position_bound")
    subprocess.run(["c++", "-std=c++20", "-O2", f"-I{directory}", f"-I{ROOT / 'runtime/src'}",
                    f"-I{ROOT.parents[1] / 'common/src'}",
                    ROOT / "tools/shader_scan.cpp", *(gpu / f"{n}.cpp" for n in names),
                    "-o", directory / "shader_scan"], check=True)
    return directory / "shader_scan"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--choices", type=int, default=6000)
    arguments = parser.parse_args(argv)
    files = [f for p in arguments.paths
             for f in (sorted(p.rglob("*")) if p.is_dir() else [p]) if f.is_file()]
    with ProcessPoolExecutor(4) as pool:
        unique = {hashlib.sha1(b).hexdigest()[:12]: b
                  for found in pool.map(binaries_of, files, chunksize=8) for b in found}
    print(f"{len(files)} files, {len(unique)} shader binaries")
    arguments.out.mkdir(mode=0o700, parents=True, exist_ok=True)
    for old in arguments.out.glob("*.vert"):
        old.unlink()
    with tempfile.TemporaryDirectory() as temporary:
        generator = build(Path(temporary))

        def generate(item):
            name, data = item
            path = arguments.out / f"{name}.shbin"
            path.write_bytes(data)
            return name, subprocess.run(
                [generator, path, arguments.out / name, str(arguments.choices)],
                check=True, capture_output=True, text=True).stdout

        with ThreadPoolExecutor(4) as pool:
            for name, log in pool.map(generate, unique.items()):
                print(f"{name}\n  " + log.strip().replace("\n", "\n  "))
    shaders = sorted(arguments.out.glob("*.vert"))
    bad = {}
    for path in shaders:
        for problem in problems(path, fast=True):
            bad.setdefault(problem, []).append(path)
    for problem, paths in sorted(bad.items()):
        print(f"{len(paths)} x {problem}, such as {os.path.basename(paths[0])}")
    print(f"{len(shaders)} vertex shaders, {sum(map(len, bad.values()))} over a limit")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
