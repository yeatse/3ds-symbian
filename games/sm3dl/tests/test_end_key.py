import subprocess
from pathlib import Path


def test_end_key(tmp_path):
    root = Path(__file__).resolve().parents[1]
    src = root / "runtime/src"
    binary = tmp_path / "end_key"
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Werror",
            f"-I{src}",
            root / "tests/end_key_test.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
