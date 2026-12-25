import subprocess
from pathlib import Path


def test_tilt_tracker(tmp_path):
    root = Path(__file__).resolve().parents[1]
    src = root / "runtime/src"
    binary = tmp_path / "motion"
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Werror",
            f"-I{src}",
            root / "tests/motion_test.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
