import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

import dsp_arm_run

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.skipif(shutil.which("c++") is None, reason="no host C++ compiler")
def test_dsp_core(tmp_path):
    binary = tmp_path / "dsp_core_test"
    subprocess.run(
        ["c++", "-std=c++20", "-O1", "-Wall", "-Werror", f"-I{ROOT / 'src'}",
         str(ROOT / "tests/dsp_core_test.cpp"), str(ROOT / "src/audio/dsp_core.cpp"),
         "-o", str(binary)],
        check=True,
    )
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


def _golden():
    text = (ROOT / "tests/dsp_core_test.cpp").read_text()
    block = re.search(r"kGolden\[\] = \{([^}]*)\}", text).group(1)
    return [int(v, 16) for v in re.findall(r"0x([0-9a-f]+)ull", block)]


@pytest.mark.skipif(
    dsp_arm_run.built() is None,
    reason="no runtime build",
)
def test_dsp_core_armv6():
    """The runtime's ARMv6 build of the core matches the host golden hashes."""
    unicorn = pytest.importorskip("unicorn")
    pytest.importorskip("elftools")
    del unicorn
    sdk = os.environ.get("SYMBIAN_SDK", str(Path.home() / "symbian-sdk"))
    if not (Path(sdk) / "bin/ld.lld").exists():
        pytest.skip("no Symbian SDK")
    golden = _golden()
    with __import__("tempfile").TemporaryDirectory() as tmp:
        elf = dsp_arm_run.build(sdk, Path(tmp))
        full = dsp_arm_run.run(elf, range(len(golden)), 700, False)
        lite = dsp_arm_run.run(elf, range(2), 700, True)
    assert [h for h, _ in full] == golden
    # Half-rate mixing keeps every buffer position and status exact.
    assert [s for _, s in lite] == [s for _, s in full[:2]]
