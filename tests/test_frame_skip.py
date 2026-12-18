import subprocess
from pathlib import Path


def test_frame_skip(tmp_path):
    root = Path(__file__).resolve().parents[1]
    src = root / "runtime/src"
    binary = tmp_path / "frame_skip"
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Werror",
            f"-I{src}",
            root / "tests/frame_skip_test.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
