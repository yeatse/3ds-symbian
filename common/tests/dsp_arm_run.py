#!/usr/bin/env python3
"""Builds the DSP core for ARMv6 with the runtime's flags and runs dsp_fuzz under Unicorn."""

import argparse
import json
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STOP = 0x00F00000


def built():
    """The build directory of a game that has been built, or None."""
    games = sorted((ROOT.parent / "games").glob("*/runtime/.symbian/build/compile_commands.json"))
    return games[0].parent if games else None


def runtime_flags(build):
    """Compile flags of dsp_core.cpp from the runtime build, minus output and input."""
    commands = json.loads((build / "compile_commands.json").read_text())
    entry = next(e for e in commands if e["file"].endswith("audio/dsp_core.cpp"))
    args = entry.get("arguments") or shlex.split(entry["command"])
    out, skip = [], False
    for a in args[1:]:
        if skip:
            skip = False
            continue
        if a in ("-o", "-c"):
            skip = True
            continue
        out.append(a)
    return args[0], out


def build(sdk, work, core=None):
    """Compiles and links the harness; returns the ELF path."""
    runtime = built()
    cxx, flags = runtime_flags(runtime)
    objs = []
    for src in (core or ROOT / "src/audio/dsp_core.cpp", ROOT / "tests/dsp_arm_harness.cpp"):
        obj = work / (Path(src).stem + ".o")
        subprocess.run([cxx, *flags, "-DCTR_FREESTANDING", f"-I{ROOT / 'tests'}", "-c", str(src), "-o", str(obj)],
                       check=True, cwd=runtime / "cmake", capture_output=False)
        objs.append(str(obj))
    elf = work / "dsp_arm.elf"
    subprocess.run([str(Path(sdk) / "bin/ld.lld"), "-static", "-nostdlib", "--no-pie", "-e", "Run",
                    "-Ttext=0x10000", "--gc-sections", "-u", "Bench", "-o", str(elf), *objs], check=True)
    return elf


def _machine(elf):
    """Unicorn with the ELF loaded; returns (uc, symbols)."""
    from elftools.elf.elffile import ELFFile
    from unicorn import UC_ARCH_ARM, UC_MODE_ARM, Uc
    from unicorn import arm_const as a

    with open(elf, "rb") as f:
        e = ELFFile(f)
        segments = [(s["p_vaddr"], s.data(), s["p_memsz"]) for s in e.iter_segments() if s["p_type"] == "PT_LOAD"]
        syms = {s.name: s["st_value"] for s in e.get_section_by_name(".symtab").iter_symbols()}
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM, cpu=a.UC_CPU_ARM_1176)
    pages = sorted({p for v, _, n in segments for p in range(v >> 12, (v + n + 0xFFF) >> 12)})
    start = prev = pages[0]
    for p in pages[1:] + [None]:
        if p != prev + 1:
            uc.mem_map(start << 12, (prev - start + 1) << 12)
            start = p
        prev = p
    for vaddr, data, _ in segments:
        uc.mem_write(vaddr, data)
    uc.mem_map(STOP, 0x1000)
    uc.mem_map(0x0F000000, 0x100000)  # stack
    uc.reg_write(a.UC_ARM_REG_C1_C0_2, uc.reg_read(a.UC_ARM_REG_C1_C0_2) | (0xF << 20))
    uc.reg_write(a.UC_ARM_REG_FPEXC, 0x40000000)
    uc.reg_write(a.UC_ARM_REG_SP, 0x0F0FFF00)
    uc.reg_write(a.UC_ARM_REG_LR, STOP)
    return uc, syms


def count(elf, frames, lite, by_function=None):
    """Instructions Bench(frames, lite) executes, optionally per function."""
    from unicorn import UC_HOOK_BLOCK
    from unicorn import arm_const as a

    uc, syms = _machine(elf)
    total = [0]
    sizes = {}

    def block(uc_, address, size, _):
        n = sizes.get(address)
        if n is None:
            n = sizes[address] = size // 4
        total[0] += n
        if by_function is not None:
            by_function[address] += n

    uc.hook_add(UC_HOOK_BLOCK, block)
    uc.reg_write(a.UC_ARM_REG_R0, frames)
    uc.reg_write(a.UC_ARM_REG_R1, 1 if lite else 0)
    uc.emu_start(syms["Bench"] & ~1, STOP)
    return total[0]


def run(elf, seeds, frames, lite):
    """Runs Run(seed, frames, lite) per seed; returns [(hash, status hash)]."""
    from elftools.elf.elffile import ELFFile
    from unicorn import UC_ARCH_ARM, UC_MODE_ARM, Uc
    from unicorn import arm_const as a

    with open(elf, "rb") as f:
        e = ELFFile(f)
        segments = [(s["p_vaddr"], s.data(), s["p_memsz"]) for s in e.iter_segments() if s["p_type"] == "PT_LOAD"]
        symtab = e.get_section_by_name(".symtab")
        syms = {s.name: s["st_value"] for s in symtab.iter_symbols()}
    results = []
    for seed in seeds:
        uc = Uc(UC_ARCH_ARM, UC_MODE_ARM, cpu=a.UC_CPU_ARM_1176)
        pages = sorted({p for v, _, n in segments for p in range(v >> 12, (v + n + 0xFFF) >> 12)})
        start = prev = pages[0]
        for p in pages[1:] + [None]:
            if p != prev + 1:
                uc.mem_map(start << 12, (prev - start + 1) << 12)
                start = p
            prev = p
        for vaddr, data, _ in segments:
            uc.mem_write(vaddr, data)
        uc.mem_map(STOP, 0x1000)
        uc.mem_map(0x0F000000, 0x100000)  # stack
        uc.reg_write(a.UC_ARM_REG_C1_C0_2, uc.reg_read(a.UC_ARM_REG_C1_C0_2) | (0xF << 20))
        uc.reg_write(a.UC_ARM_REG_FPEXC, 0x40000000)
        uc.reg_write(a.UC_ARM_REG_SP, 0x0F0FFF00)
        uc.reg_write(a.UC_ARM_REG_LR, STOP)
        uc.reg_write(a.UC_ARM_REG_R0, seed)
        uc.reg_write(a.UC_ARM_REG_R1, frames)
        uc.reg_write(a.UC_ARM_REG_R2, 1 if lite else 0)
        uc.emu_start(syms["Run"] & ~1, STOP)
        raw = uc.mem_read(syms["gResult"], 16)
        results.append((int.from_bytes(raw[:8], "little"), int.from_bytes(raw[8:], "little")))
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", default=os.environ.get("SYMBIAN_SDK", str(Path.home() / "symbian-sdk")))
    parser.add_argument("--frames", type=int, default=700)
    parser.add_argument("--seeds", type=int, default=6)
    parser.add_argument("--lite", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        elf = build(args.sdk, Path(tmp))
        for seed, (h, hs) in enumerate(run(elf, range(args.seeds), args.frames, args.lite)):
            print(f"{seed} 0x{h:016x} 0x{hs:016x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
