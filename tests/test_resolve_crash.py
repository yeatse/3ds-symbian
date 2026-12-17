import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import resolve_crash  # noqa: E402

SYMBOLS = [
    (0x98D0, 0x10, "oot3d::WatchFaults()"),
    (0x98E0, 0x200, "oot3d::(anonymous namespace)::OnFault(TExcType)"),
    (0x20000, 0x400, "oot3d::gpu::Draw()"),
]

REPORT = """OOT3D CRASH thread=gpu exc=9 sp=0x1c4bf9f8
exe code 0x81edc000-0x81fd753c, WatchFaults at h:18d1, guest delta 0x245c3000
stack words, then code addresses on it (h: exe offset, g: guest original):
 +000 00000001 00000002 00000003 00000004
 +198 h:18e1
 +1cc h:18124
 +1d0 h:90000
 +020 g:00100000
"""


def test_annotate_names_exe_offsets():
    out = resolve_crash.annotate(REPORT, SYMBOLS).splitlines()
    assert out[4] == " +198 h:18e1  oot3d::(anonymous namespace)::OnFault(TExcType)+0x0"
    assert out[5] == " +1cc h:18124  oot3d::gpu::Draw()+0x124"
    assert out[6] == " +1d0 h:90000"
    assert out[7] == " +020 g:00100000"
    assert out[3] == " +000 00000001 00000002 00000003 00000004"


def test_missing_anchor_is_an_error():
    try:
        resolve_crash.annotate("OOT3D CRASH thread=gpu\n", SYMBOLS)
    except ValueError:
        return
    raise AssertionError("expected ValueError")
