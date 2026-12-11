#!/usr/bin/env python3
"""Validates GLSL ES 1.00 shaders against the BCM2763 rules in SPEC 2.4.

Each file must be *.vert or *.frag. A shader fails when glslangValidator
rejects it as `#version 100` ES, or when it uses a construct the target
driver or the spec forbids. Exit status is the number of failing files.

Usage:
    validate_shaders.py FILE_OR_DIR...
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
    return [line for line in output.splitlines() if line.strip()]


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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("paths", type=Path, nargs="+")
    args = parser.parse_args(argv)
    validator = shutil.which("glslangValidator")
    if validator is None:
        raise SystemExit("glslangValidator is not installed")
    failures = 0
    files = shaders(args.paths)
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
