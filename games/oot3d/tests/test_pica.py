import os
import subprocess
from pathlib import Path

import pytest

from validate_shaders import main


def test_generated_programs_and_geometry(tmp_path):
    root = Path(__file__).resolve().parents[1]
    src = root / "runtime/src"
    binary = tmp_path / "pica"
    (tmp_path / "e32debug.h").write_text(
        "struct RDebug { static void Printf(const char*,...){} };\n"
    )
    (tmp_path / "runtime.h").write_text(
        "#include <cstdint>\nnamespace ctr {"
        "[[noreturn]] void Fatal(const char*,std::uint32_t); }\n"
    )
    (tmp_path / "GLES2").mkdir()
    (tmp_path / "GLES2/gl2.h").write_text("using GLuint = unsigned int;\n")
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Werror",
            f"-I{tmp_path}",
            f"-I{src}",
            f"-I{root.parents[1] / 'common/src'}",
            root / "tests/pica_test.cpp",
            src / "gpu/pica_cmd.cpp",
            src / "gpu/geometry.cpp",
            src / "gpu/position_bound.cpp",
            src / "gpu/draw_specialization.cpp",
            src / "gpu/lighting.cpp",
            src / "gpu/tev_shader_gen.cpp",
            src / "gpu/vshader_trans.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
    assert main([str(tmp_path)]) == 0


def test_gpu_armv6_memory_loops(tmp_path):
    """Exercise the ARM-only LDM/CMPEQ loop and rotated hash on an ARM1176."""
    root = Path(__file__).resolve().parents[1]
    build = root / "runtime/.symbian/build"
    sdk = Path(os.environ.get("SYMBIAN_SDK", Path.home() / "symbian-sdk"))
    if not (build / "compile_commands.json").exists() or not (sdk / "bin/ld.lld").exists():
        pytest.skip("requires a Symbian build")
    pytest.importorskip("unicorn")
    pytest.importorskip("elftools")
    from unicorn import arm_const as arm

    import dsp_arm_run

    source = tmp_path / "memory.cpp"
    source.write_text("""
#include "gpu/texture_hash.h"
#include "gpu/vertex_cache.h"

extern "C" int memcmp(const void* a, const void* b, size_t n) {
  auto* x = static_cast<const uint8_t*>(a);
  auto* y = static_cast<const uint8_t*>(b);
  for (size_t i = 0; i < n; ++i) {
    if (x[i] != y[i]) return x[i] - y[i];
  }
  return 0;
}

extern "C" uint64_t Run(const uint8_t* data, uint32_t length) {
  using namespace ctr::gpu;
  return VertexSnapshot::EqualRange(data, data + 8192, length)
             ? FastHash(data, length)
             : 0;
}
""")
    cxx, flags = dsp_arm_run.runtime_flags(build)
    obj, elf = tmp_path / "memory.o", tmp_path / "memory.elf"
    subprocess.run([cxx, *flags, "-c", source, "-o", obj], check=True, cwd=build / "cmake")
    subprocess.run([sdk / "bin/ld.lld", "-static", "-nostdlib", "--no-pie", "-e", "Run",
                    "-Ttext=0x10000", "--gc-sections", "-o", elf, obj], check=True)
    uc, symbols = dsp_arm_run._machine(elf)
    base = 0x01000000
    uc.mem_map(base, 16384)
    data = bytes((i * 73 + 9) & 255 for i in range(4096))

    def run(start, length):
        uc.reg_write(arm.UC_ARM_REG_R0, start)
        uc.reg_write(arm.UC_ARM_REG_R1, length)
        uc.reg_write(arm.UC_ARM_REG_LR, dsp_arm_run.STOP)
        uc.emu_start(symbols["Run"], dsp_arm_run.STOP)
        return (uc.reg_read(arm.UC_ARM_REG_R1) << 32) | uc.reg_read(arm.UC_ARM_REG_R0)

    for offset in range(4):
        start = base + offset
        uc.mem_write(start, data)
        uc.mem_write(start + 8192, data)
        assert run(start, 11) == 0xEB925054D3115A49
        assert run(start, 32) == 0xE20FAF6A132B14D0
        assert run(start, 4096) == 0xB367C2D54A671950
        for i in (*range(64), 319, 320, 351, 352, 4095):
            uc.mem_write(start + i, bytes([data[i] ^ 128]))
            assert run(start, i) != 0 and run(start, 4096) == 0
            uc.mem_write(start + i, data[i:i + 1])


def test_gpu_armv6_etc1_detile(tmp_path):
    """Exercise DetileEtc1Flipped compiled with the Symbian ARMv6K flags."""
    import struct

    root = Path(__file__).resolve().parents[1]
    build = root / "runtime/.symbian/build"
    sdk = Path(os.environ.get("SYMBIAN_SDK", Path.home() / "symbian-sdk"))
    if not (build / "compile_commands.json").exists() or not (sdk / "bin/ld.lld").exists():
        pytest.skip("requires a Symbian build")
    pytest.importorskip("unicorn")
    pytest.importorskip("elftools")
    from unicorn import arm_const as arm

    import dsp_arm_run

    source = tmp_path / "etc1_run.cpp"
    source.write_text("""
#include "gpu/etc1.h"

extern "C" void Run(const std::uint8_t* src, std::uint8_t* out,
                    std::uint32_t width, std::uint32_t height) {
  ctr::gpu::DetileEtc1Flipped(src, width, height, out);
}
""")
    cxx, flags = dsp_arm_run.runtime_flags(build)
    obj, elf = tmp_path / "etc1_run.o", tmp_path / "etc1_run.elf"
    subprocess.run([cxx, *flags, "-c", source, "-o", obj], check=True, cwd=build / "cmake")
    subprocess.run([sdk / "bin/ld.lld", "-static", "-nostdlib", "--no-pie", "-e", "Run",
                    "-Ttext=0x10000", "--gc-sections", "-o", elf, obj], check=True)
    uc, symbols = dsp_arm_run._machine(elf)
    base = 0x01000000
    uc.mem_map(base, 4096)

    def flip_block(block):
        hi = (block >> 32) & 0xFFFFFFFF
        lo = block & 0xFFFFFFFF
        lo = ((lo & 0xAAAAAAAA) >> 1) | ((lo & 0x55555555) << 1)
        lo = ((lo & 0xCCCCCCCC) >> 2) | ((lo & 0x33333333) << 2)
        if hi & 1:
            tables = ((hi & 0xE0) >> 3) | ((hi & 0x1C) << 3)
            if hi & 2:
                colors = 0
                for shift in (8, 16, 24):
                    byte = (hi >> shift) & 0xFF
                    b0 = byte >> 3
                    d = byte & 7
                    if d >= 4:
                        d -= 8
                    b1 = max(0, min(31, b0 + d))
                    nd = max(-4, min(3, b0 - b1))
                    colors |= (((b1 << 3) | (nd & 7)) << shift)
                hi = colors | tables | 3
            else:
                colors = ((hi & 0xF0F0F000) >> 4) | ((hi & 0x0F0F0F00) << 4)
                hi = colors | tables | 1
        return struct.pack(">II", hi, lo)

    def pack_diff(r, dr, g, dg, b, db, t0, t1, flip, lo):
        hi = (
            ((r << 3) | (dr & 7)) << 24
            | ((g << 3) | (dg & 7)) << 16
            | ((b << 3) | (db & 7)) << 8
            | (t0 << 5) | (t1 << 2) | 2 | flip
        )
        return (hi << 32) | lo

    def pack_indiv(r0, r1, g0, g1, b0, b1, t0, t1, flip, lo):
        hi = (
            (r0 << 4 | r1) << 24
            | (g0 << 4 | g1) << 16
            | (b0 << 4 | b1) << 8
            | (t0 << 5) | (t1 << 2) | flip
        )
        return (hi << 32) | lo

    blocks = [
        pack_indiv(1, 2, 3, 4, 5, 6, 0, 7, 0, 0x01234567),
        pack_indiv(9, 10, 11, 12, 13, 14, 2, 5, 1, 0x89ABCDEF),
        pack_diff(16, -4, 12, 3, 8, -3, 1, 6, 1, 0xF0E1D2C3),
        pack_diff(0, -4, 31, 3, 15, 0, 3, 4, 1, 0x13579BDF),
    ]
    blocks += [
        pack_diff((i * 3) & 31, (i % 7) - 3, (i * 5) & 31, (i % 5) - 2,
                  (i * 7) & 31, (i % 3) - 1, i & 7, (i + 3) & 7, i & 1,
                  (0x11111111 * i) & 0xFFFFFFFF)
        for i in range(4, 16)
    ]
    src = b"".join(struct.pack("<Q", b) for b in blocks)
    expected = bytearray(len(src))
    for ty in range(2):
        top_row = (3 - 2 * ty) * 4 * 8
        bot_row = (2 - 2 * ty) * 4 * 8
        for tx in range(2):
            base_i = (ty * 2 + tx) * 4
            expected[top_row + tx * 16:top_row + tx * 16 + 8] = flip_block(blocks[base_i])
            expected[top_row + tx * 16 + 8:top_row + tx * 16 + 16] = flip_block(blocks[base_i + 1])
            expected[bot_row + tx * 16:bot_row + tx * 16 + 8] = flip_block(blocks[base_i + 2])
            expected[bot_row + tx * 16 + 8:bot_row + tx * 16 + 16] = flip_block(blocks[base_i + 3])

    uc.mem_write(base, src)
    uc.reg_write(arm.UC_ARM_REG_R0, base)
    uc.reg_write(arm.UC_ARM_REG_R1, base + 512)
    uc.reg_write(arm.UC_ARM_REG_R2, 16)
    uc.reg_write(arm.UC_ARM_REG_R3, 16)
    uc.reg_write(arm.UC_ARM_REG_LR, dsp_arm_run.STOP)
    uc.emu_start(symbols["Run"], dsp_arm_run.STOP)
    assert bytes(uc.mem_read(base + 512, len(src))) == bytes(expected)
