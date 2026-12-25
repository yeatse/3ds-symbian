import os
import shutil
import subprocess
from pathlib import Path

import numpy as np
import pytest

from tev_reference import compare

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
            "-O1",
            "-ffp-contract=off",
            f"-I{tmp_path}",
            f"-I{src}",
            f"-I{root.parents[1] / 'common/src'}",
            root / "tests/pica_test.cpp",
            src / "gpu/pica_cmd.cpp",
            src / "gpu/index_clusters.cpp",
            src / "gpu/position_bound.cpp",
            src / "gpu/fog_table.cpp",
            src / "gpu/lighting.cpp",
            src / "gpu/tev_shader_gen.cpp",
            src / "gpu/vertex_specializer.cpp",
            src / "gpu/vshader_trans.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
    assert main([str(tmp_path)]) == 0
    rng = np.random.default_rng(1)
    checked = 0
    for regs in sorted(tmp_path.glob("material*.regs")):
        difference = compare(tmp_path, regs.stem, rng)
        if difference is not None:
            checked += 1
            assert difference < 1e-4, regs.stem
    assert checked > 120
    # The two stages of a material must agree on varyings and shared uniforms.
    validator = shutil.which("glslangValidator")
    if validator:
        for fragment in tmp_path.glob("material*.frag"):
            subprocess.run([validator, "-l", fragment.with_suffix(".vert"), fragment], check=True)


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
