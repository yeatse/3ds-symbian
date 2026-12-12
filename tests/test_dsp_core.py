import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.skipif(shutil.which("c++") is None, reason="no host C++ compiler")
def test_dsp_core(tmp_path):
    binary = tmp_path / "dsp_core_test"
    subprocess.run(
        ["c++", "-std=c++20", "-O1", "-Wall", "-Werror", f"-I{ROOT / 'runtime/src'}",
         str(ROOT / "tests/dsp_core_test.cpp"), str(ROOT / "runtime/src/audio/dsp_core.cpp"),
         "-o", str(binary)],
        check=True,
    )
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
