#!/usr/bin/env python3
"""Finds GLSL ES 1.00 shaders that the Nokia 808 is known to refuse.

The driver refuses some programs when linking (too many relative uniform reads)
and others only at their first draw (too many values in registers). No desktop
driver has these limits. The numbers come from programs drawn on the phone; see
docs/development.md. A shader that passes has no known problem, no more.

The value count lowers a shader to scalar SSA with glslang and spirv-opt and
takes the most scalars alive at once, without uniforms, which are streamed.

Usage:
    gpu_limits.py [--fast] FILE_OR_DIR...
"""

import argparse
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def modern(source: str, vertex: bool) -> str:
    """Rewrites ES 1.00 for a front end that emits SPIR-V."""
    source = re.sub(r"^\s*#version.*|\bprecision [^;]*;", "", source, flags=re.M)
    source = re.sub(r"\b(buffer|sample|shared|smooth)\b", r"\1_", source)
    source = re.sub(r"\battribute\b", "in", source)
    source = re.sub(r"\bvarying\b", "out" if vertex else "in", source)
    source = re.sub(r"\btexture(2D|Cube)\b", "texture", source)
    source = re.sub(r"\btexture2DProj\b", "textureProj", source)
    if not vertex:
        source = "out vec4 fragment;\n" + source.replace("gl_FragColor", "fragment")
    return "#version 450\n" + source


def disassemble(source: str, vertex: bool) -> str:
    stage = "vert" if vertex else "frag"
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory)
        (path / f"s.{stage}").write_text(modern(source, vertex))
        for command in (
            ["glslangValidator", "-G", "--aml", "--amb", "-o", "s.spv", f"s.{stage}"],
            ["spirv-opt", "-O", "--loop-unroll", "--ccp", "--eliminate-dead-branches",
             "--simplify-instructions", "--redundancy-elimination", "--local-redundancy-elimination",
             "--eliminate-dead-code-aggressive", "s.spv", "-o", "o.spv"],
        ):
            run = subprocess.run(command, cwd=path, capture_output=True, text=True)
            if run.returncode:
                raise ValueError(run.stdout + run.stderr)
        return subprocess.run(["spirv-dis", "--raw-id", "--no-color", "o.spv"], cwd=path,
                              capture_output=True, text=True, check=True).stdout


class Program:
    """Scalar SSA of the only function: blocks of (results, operands)."""

    def __init__(self, text: str):
        self.size, self.kind, self.free = {}, {}, set()
        self.value = {}  # id -> list of scalars; None is free (constant, uniform)
        self.blocks, self.order, self.phis = {}, [], {}
        self.dynamic_reads = self.fetches = 0
        types, pointers, storage, pointee, block = {}, {}, {}, {}, None
        dynamic = set()
        for line in text.splitlines():
            m = re.match(r"\s*(?:(%\S+) = )?(Op\w+)\s*(.*)", line)
            if not m:
                continue
            out, op, rest = m.groups()
            a = rest.split()
            if op == "OpTypeVector":
                types[out] = int(a[1])
            elif op in ("OpTypeFloat", "OpTypeInt", "OpTypeBool"):
                types[out] = 1
            elif op == "OpTypePointer":
                pointers[out] = a[0]
                pointee[out] = a[1]
            elif op.startswith("OpConstant") or op == "OpUndef":
                self.value[out] = [None] * types.get(a[0], 1)
            elif op == "OpVariable":
                storage[out] = pointers[a[0]]
                if pointers[a[0]] == "Function":
                    raise ValueError("variable left: " + line)
            elif op == "OpLabel":
                block = out
                self.order.append(out)
                self.blocks[out] = ([], [])
            elif block is None:
                continue
            elif op == "OpAccessChain":
                storage[out] = storage[a[1]]
                self.value[out] = [s for i in a[2:] for s in self.value[i]]
                if storage[out] == "UniformConstant" and any(self.value[out]):
                    dynamic.add(out)
            elif op == "OpLoad":
                n = types.get(a[0], 0)
                if storage.get(a[1]) == "Input":
                    # One register per component from the first use on.
                    self.emit(out, n, [])
                elif a[1] in dynamic:
                    self.dynamic_reads += 1
                    self.emit(out, n, self.value[a[1]])
                else:
                    self.value[out] = [None] * n
            elif op == "OpStore":
                self.blocks[block][0].append(([], self.use(a[1]) + self.value.get(a[0], []), "store"))
            elif op == "OpVectorShuffle":
                joined = self.value[a[1]] + self.value[a[2]]
                self.value[out] = [None if i == "0xFFFFFFFF" else joined[int(i)] for i in a[3:]]
            elif op == "OpCompositeConstruct":
                self.value[out] = [s for i in a[1:] for s in self.value[i]]
            elif op == "OpCompositeExtract":
                self.value[out] = [self.value[a[1]][int(a[2])]]
            elif op == "OpCompositeInsert":
                self.value[out] = list(self.value[a[2]])
                self.value[out][int(a[3])] = self.value[a[1]][0]
            elif op == "OpPhi":
                n = types[a[0]]
                self.value[out] = [f"{out}.{i}" for i in range(n)]
                self.phis.setdefault(block, []).append((out, a[1:]))
            elif op in ("OpBranch", "OpBranchConditional", "OpReturn", "OpKill", "OpSwitch",
                        "OpUnreachable"):
                if op == "OpBranchConditional":
                    self.blocks[block][0].append(([], self.use(a[0]), "branch"))
                self.blocks[block][1].extend(
                    i for i in (a[1:3] if op == "OpBranchConditional" else a[:1]))
            elif out and op not in ("OpFunction",):
                n = types.get(a[0], 0)
                if "Image" in op:
                    self.fetches += 1
                operands = [i for i in a[1:] if i.startswith("%") and i in self.value]
                if op == "OpDot" or "Image" in op or op == "OpAny" or op == "OpAll":
                    used = [s for i in operands for s in self.use(i)]
                    if op != "OpDot" or used:
                        self.emit(out, n, used)
                    else:
                        self.value[out] = [None]
                    continue
                if op == "OpExtInst" and a[2] in ("Cross", "Normalize", "Length", "Reflect"):
                    self.emit(out, n, [s for i in operands for s in self.use(i)])
                    continue
                names = []
                for i in range(n):
                    used = [self.value[o][i if len(self.value[o]) > 1 else 0] for o in operands]
                    used = [s for s in used if s]
                    if not used:
                        names.append(None)
                        continue
                    names.append(f"{out}.{i}")
                    self.blocks[block][0].append(([names[-1]], used, op))
                self.value[out] = names
            if out and block is None and op == "OpVariable":
                continue
            self._block = block

    _block = None

    def use(self, i):
        return [s for s in self.value[i] if s]

    def emit(self, out, n, used):
        self.value[out] = [f"{out}.{i}" for i in range(n)]
        self.blocks[self.order[-1]][0].append((list(self.value[out]), [s for s in used if s], "x"))

    def pressure(self) -> int:
        """Most scalars alive at once, taking the instructions in order."""
        before = {b: set() for b in self.order}
        peak, changed = 0, True
        while changed:
            changed = False
            for b in reversed(self.order):
                alive = set()
                for s in self.blocks[b][1]:
                    alive |= before[s] - {f"{p}.{i}" for p, _ in self.phis.get(s, [])
                                          for i in range(len(self.value[p]))}
                    for _, pairs in self.phis.get(s, []):
                        for value, parent in zip(pairs[::2], pairs[1::2]):
                            if parent == b:
                                alive |= set(self.use(value))
                peak = max(peak, len(alive))
                for results, used, _ in reversed(self.blocks[b][0]):
                    live = [r for r in results if r in alive]
                    if results and not live:
                        continue
                    alive -= set(results)
                    alive |= set(used)
                    peak = max(peak, len(alive))
                if alive != before[b]:
                    before[b] = alive
                    changed = True
        return peak


def measure(path: Path):
    source = path.read_text()
    program = Program(disassemble(source, path.suffix == ".vert"))
    return path, program.pressure(), program.dynamic_reads, program.fetches


MAX_READS = 15  # relative uniform reads; 16 fail to link
MAX_MIXED_READS = 13  # the same if not all are operands of dot(); 14 fail to draw
MAX_SHARED_READS = 3  # rows kept in a variable for several uses; 6 fail to draw
MAX_ALIVE = {".vert": 47, ".frag": 40}  # scalars
MAX_FETCHES = 30


def relative_reads(source: str) -> tuple[int, int, int]:
    """Counts relative uniform reads: all, outside of dot(), kept for reuse."""
    arrays = "|".join(re.findall(r"\buniform\b[^;]*?(\w+)\s*\[", source))
    if not arrays:
        return 0, 0, 0
    read = re.compile(rf"\b(?:{arrays})\[[^\]]*[A-Za-z_][^\]]*\]")
    calls = set(re.findall(r"\bvoid (\w+)\(", source))
    statements = re.split(r"[;{}]", source)
    total = mixed = shared = 0
    for i, statement in enumerate(statements):
        n = len(read.findall(statement))
        if not n:
            continue
        total += n
        if "dot(" in statement:
            continue
        mixed += n
        call = re.match(r"\s*(\w+)\(", statement)
        if call and call[1] in calls:
            shared += n
            continue
        # A whole row, not something computed from it.
        target = re.match(rf"\s*(?:\w+ )*(\w+)(?:\.xyzw?)? = \(*{read.pattern}(?:\.\w+|\))*\s*$",
                          statement)
        uses = 0
        for later in statements[i + 1:] if target else []:
            if re.search(rf"\b{target[1]}(\.xyzw)? = ", later):
                break
            uses += len(re.findall(rf"\b{target[1]}\b", later))
        shared += uses > 1
    return total, mixed, shared


def problems(path: Path, fast: bool = False) -> list[str]:
    """Lists the limits that the shader exceeds; fast leaves out the registers."""
    source = path.read_text()
    found = []
    total, mixed, shared = relative_reads(source)
    if total > MAX_READS:
        found.append(f"{total} relative uniform reads, the driver links {MAX_READS}")
    elif mixed and total > MAX_MIXED_READS:
        found.append(f"{total} relative uniform reads, {mixed} outside of dot(), "
                     f"{MAX_MIXED_READS} known to draw")
    if shared > MAX_SHARED_READS:
        found.append(f"{shared} relative reads kept for several uses, "
                     f"{MAX_SHARED_READS} known to draw")
    if not fast:
        _, alive, _, fetches = measure(path)
        if alive > MAX_ALIVE[path.suffix]:
            found.append(f"{alive} scalars alive, {MAX_ALIVE[path.suffix]} known to draw")
        if fetches > MAX_FETCHES:
            found.append(f"{fetches} texture fetches, {MAX_FETCHES} known to draw")
    return found


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path)
    parser.add_argument("--fast", action="store_true", help="only check the relative reads")
    arguments = parser.parse_args(argv)
    files = []
    for p in arguments.paths:
        files += sorted(p.rglob("*.vert")) + sorted(p.rglob("*.frag")) if p.is_dir() else [p]
    bad = 0
    with ThreadPoolExecutor(4) as pool:
        for path, found in zip(files, pool.map(lambda f: problems(f, arguments.fast), files)):
            bad += bool(found)
            for problem in found:
                print(f"{path}: {problem}")
    print(f"{len(files)} shaders, {bad} over a limit")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
