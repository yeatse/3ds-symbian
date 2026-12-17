import subprocess
from pathlib import Path

from validate_shaders import main


def test_generated_programs_and_geometry(tmp_path):
    root = Path(__file__).resolve().parents[1]
    src = root / "runtime/src"
    binary = tmp_path / "pica"
    (tmp_path / "e32debug.h").write_text(
        "struct RDebug { static void Printf(const char*,...){} };\n"
    )
    (tmp_path / "runtime.h").write_text(
        "#include <cstdint>\nnamespace oot3d {"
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
            root / "tests/pica_test.cpp",
            src / "gpu/pica_cmd.cpp",
            src / "gpu/geometry.cpp",
            src / "gpu/position_bound.cpp",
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
