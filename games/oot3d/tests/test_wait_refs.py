import subprocess
from pathlib import Path


def test_wait_references(tmp_path):
    root = Path(__file__).resolve().parents[1]
    binary = tmp_path / "wait_refs"
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Werror",
            f"-I{root / 'runtime/src'}",
            root / "tests/wait_refs_test.cpp",
            "-o",
            binary,
        ],
        check=True,
    )
    subprocess.run([binary], check=True, cwd=tmp_path)
