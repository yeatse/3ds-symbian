#!/usr/bin/env python3
"""Validates GLSL ES 1.00 shaders against the BCM2763 rules in SPEC 2.4.

Each file must be *.vert or *.frag. A shader fails when glslangValidator
rejects it as `#version 100` ES, or when it uses a construct the target
driver or the spec forbids. Exit status is the number of failing files.

Usage:
    validate_shaders.py [--log EMULATOR_LOG]... FILE_OR_DIR...
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FORBIDDEN = [
    (re.compile(r"^\s*#\s*define\s+\w+\("), "function-like macro"),
    (re.compile(r"\btexelFetch\b"), "texelFetch"),
    (re.compile(r"\bgl_VertexID\b"), "gl_VertexID"),
    (re.compile(r"\bgl_FragData\s*\[\s*[1-9]"), "multiple render targets"),
    (re.compile(r"\b[iu]sampler\w*"), "integer sampler"),
    (re.compile(r"^\s*#\s*extension\b"), "extension directive"),
    (re.compile(r"^\s*#\s*version\s+(?!100\b)"), "version other than 100"),
]
FRAGMENT_DEFAULT = re.compile(r"^\s*precision\s+mediump\s+float\s*;", re.M)
HIGHP_FLOAT = re.compile(r"^\s*precision\s+highp\s+float\s*;", re.M)
PROGRAM = re.compile(r"OOT3D gpu program (\d+): key ([\da-fA-F]{16})\b")


def lint(path: Path, source: str) -> list[str]:
    problems = []
    for number, line in enumerate(source.splitlines(), 1):
        code = line.split("//", 1)[0]
        for pattern, name in FORBIDDEN:
            if pattern.search(code):
                problems.append(f"{path}:{number}: {name}")
    if path.suffix == ".frag":
        if not FRAGMENT_DEFAULT.search(source):
            problems.append(f"{path}: missing 'precision mediump float;'")
        if HIGHP_FLOAT.search(source):
            problems.append(f"{path}: default highp float in fragment")
    return problems


def compile_es100(validator: str, path: Path, source: str) -> list[str]:
    if not re.search(r"^\s*#\s*version\s+100\b", source, re.M):
        source = "#version 100\n" + source
    with tempfile.TemporaryDirectory() as directory:
        staged = Path(directory) / ("shader" + path.suffix)
        staged.write_text(source)
        result = subprocess.run(
            [validator, staged],
            capture_output=True,
            text=True,
        )
    if result.returncode == 0:
        return []
    output = (result.stdout + result.stderr).replace(str(staged), str(path))
    return [line for line in output.splitlines() if line.strip()] or [
        f"{path}: validator exited with status {result.returncode}"
    ]


def shaders(arguments: list[Path]) -> list[Path]:
    found = []
    for argument in arguments:
        if argument.is_dir():
            found += sorted(argument.rglob("*.vert"))
            found += sorted(argument.rglob("*.frag"))
        elif argument.suffix in (".vert", ".frag"):
            found.append(argument)
        else:
            raise SystemExit(f"{argument}: expected .vert, .frag or a dir")
    return found


def check_coverage(logs: list[Path], files: list[Path]) -> list[str]:
    """Check one complete program sequence per log against paired dumps."""
    problems = []
    expected = set()
    for log in logs:
        records = PROGRAM.findall(log.read_text(errors="replace"))
        if not records or any(
            int(number) != i for i, (number, _) in enumerate(records)
        ):
            problems.append(f"{log}: missing or non-contiguous program log")
        expected.update(key.lower() for _, key in records)
    sources = {}
    for path in files:
        name = path.name.lower()
        if name in sources and path.read_bytes() != sources[name].read_bytes():
            problems.append(f"{path}: source differs from {sources[name]}")
        sources[name] = path
    for key in sorted(expected):
        for stage in ("vert", "frag"):
            if f"{key}.{stage}" not in sources:
                problems.append(f"missing dump for {key}.{stage}")
    if not problems:
        print(f"{len(expected)} logged programs have both stages")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("paths", type=Path, nargs="+")
    parser.add_argument("--log", type=Path, action="append", default=[])
    args = parser.parse_args(argv)
    validator = shutil.which("glslangValidator")
    if validator is None:
        raise SystemExit("glslangValidator is not installed")
    failures = 0
    files = shaders(args.paths)
    if not files:
        print("no shaders found", file=sys.stderr)
        return 1
    if args.log:
        problems = check_coverage(args.log, files)
        if problems:
            print("\n".join(problems), file=sys.stderr)
            return 1
    for path in files:
        source = path.read_text()
        problems = lint(path, source) + compile_es100(validator, path, source)
        if problems:
            failures += 1
            print("\n".join(problems))
    print(f"{len(files) - failures}/{len(files)} shaders passed")
    return min(failures, 125)


if __name__ == "__main__":
    sys.exit(main())
