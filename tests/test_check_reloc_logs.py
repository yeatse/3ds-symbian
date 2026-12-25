"""Synthetic trap evidence for the relocation log checker."""

import pytest

from check_reloc_logs import check_runs, inspect_run


def run_log(pad: int, base: int) -> str:
    return f"""iOS CPU backend: dyncom
OOT3D runtime start
OOT3D_TRAP base={base:#x}
OOT3D_TRAP armed base=0x{base:X}
OOT3D loaded patches=406 relocs=34202 pad_mb={pad}
OOT3D gsp vblanks=300 frames=70
"""


def test_three_pads():
    runs = [run_log(p, 0x24666000 + (p << 20)) for p in (0, 4, 12)]
    assert check_runs(runs)[4] == 0x24A66000
    with pytest.raises(ValueError, match="repeated"):
        check_runs([runs[0], runs[1], run_log(12, 0x24666000)])
    with pytest.raises(ValueError, match="pads"):
        check_runs([runs[0], runs[1], runs[1]])


def test_desktop_requires_dyncom():
    log = run_log(0, 0x24666000).replace("iOS", "Desktop")
    assert inspect_run(log) == (0, 0x24666000)
    with pytest.raises(ValueError, match="dyncom"):
        inspect_run(log.replace("dyncom", "dynarmic"))


@pytest.mark.parametrize(
    ("old", "new"),
    [
        ("dyncom", "dynarmic"),
        ("armed base", "ignored base"),
        ("armed base=0x24666000", "armed base=0x1234"),
        ("frames=70", "frames=0"),
        ("OOT3D gsp", "OOT3D_TRAP disarmed\nOOT3D gsp"),
        ("frames=70", "frames=70\nMISSED_RELOC"),
        ("frames=70", "frames=70\nOOT3D FATAL unknown IPC"),
        ("frames=70", "frames=70\nOOT3D runtime start"),
    ],
)
def test_incomplete_or_failed_run(old, new):
    with pytest.raises(ValueError):
        inspect_run(run_log(0, 0x24666000).replace(old, new))


def test_stalled_run():
    with pytest.raises(ValueError, match="stalled"):
        inspect_run(
            run_log(0, 0x24666000)
            + "OOT3D gsp vblanks=600 frames=70\n"
            + "OOT3D gsp vblanks=900 frames=70\n"
        )
