"""Tests for tools/cpu_profile.py."""

import importlib.util
import struct
from pathlib import Path

_PATH = Path(__file__).resolve().parents[1] / "tools" / "cpu_profile.py"
_SPEC = importlib.util.spec_from_file_location("cpu_profile", _PATH)
cp = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(cp)

NM = """\
00008000 00000100 T oot3d::profile::Start(int)
00008100 00000080 t oot3d::gpu::(anonymous namespace)::Write(unsigned int)
00008180 00000040 T std::__symbian::vector<int, std::__symbian::allocator<int> >::push(int)
"""
DELTA = 0x80000000
GUEST_DELTA = 0x24000000


def rec(kind, thread=0, weight=0, a=0, b=0, c=0):
    return cp.RECORD.pack(kind, thread, weight, a, b, c)


def make_profile():
    name = b"gpu".ljust(12, b"\0")
    gles = 0x90000000
    return b"".join(
        [
            rec(cp.ANCHOR, 0, 2, DELTA + 0x8000, DELTA + 0x8001, GUEST_DELTA),
            rec(cp.MODULE, 0, 0, gles, 0x1000, 0),
            cp.RECORD.pack(cp.THREAD, 0, 0, *struct.unpack("<III", name)),
            rec(cp.TICK, 0, 0, 0, 5000, 0),
            rec(cp.SAMPLE, 0, 300, 10, DELTA + 0x8110, 0),
            rec(cp.SAMPLE, 0, 500, 20, gles + 0x40, 0),
            rec(cp.CALLERS, 0, 0, DELTA + 0x8190, DELTA + 0x8120, 0),
            rec(cp.SAMPLE, 0, 200, 30, GUEST_DELTA + 0x00123456, 0),
            rec(cp.SAMPLE, 0, 100, 9000, DELTA + 0x8110, 0),
            b"\x01\x02",  # truncated tail
        ]
    )


def test_summary_places_and_owners():
    records = cp.read_records(make_profile())
    resolver = cp.build_resolver(records, cp.parse_nm(NM))
    totals, flat, owned = cp.summarize(records, resolver, start_s=5, end_s=6)
    assert totals == {"gpu": 1000}
    assert flat["gpu"]["oot3d::gpu::Write"] == 300
    assert flat["gpu"]["[GLESv2]"] == 500
    assert flat["gpu"]["guest:00123400"] == 200
    assert owned["gpu"][("std::vector::push", "[GLESv2]")] == 500


def test_window_excludes_late_samples():
    records = cp.read_records(make_profile())
    resolver = cp.build_resolver(records, cp.parse_nm(NM))
    totals, _, _ = cp.summarize(records, resolver, start_s=6)
    assert totals == {"gpu": 100}


DSO = """\
Symbol table '.dynsym' contains 3 entries:
   Num:    Value  Size Type    Bind   Vis      Ndx Name
     0: 00000000     0 NOTYPE  LOCAL  DEFAULT  UND
     1: 00000074     4 FUNC    GLOBAL DEFAULT    1 glActiveTexture@@libglesv2.dll
     2: 0000007c     4 FUNC    GLOBAL DEFAULT    1 glBindBuffer@@libglesv2.dll
"""
RELOCS = """\
00119b9c  00007516 R_ARM_JUMP_SLOT        00000000   glBindTexture@libglesv2.dll
0001a7a8  0044a10a R_ARM_THM_CALL         00000000   glBindTexture
"""


def test_dso_and_plt_parsing():
    assert cp.parse_dso(DSO) == {1: "glActiveTexture", 3: "glBindBuffer"}
    assert cp.parse_plt_relocs(RELOCS) == {0x119B9C: "glBindTexture"}


def test_exports_and_imports_name_dll_pcs():
    gles = 0x90000000
    data = make_profile()[:-2] + b"".join(
        [
            rec(cp.EXPORT, 0, 0, 1, gles + 0x10, 0),
            rec(cp.EXPORT, 0, 0, 7, gles + 0x30, 0),
            rec(cp.IMPORT, 0, 0, DELTA + 0x119B9C, gles + 0x38, 0),
        ]
    )
    records = cp.read_records(data)
    resolver = cp.build_resolver(
        records,
        cp.parse_nm(NM),
        {0: cp.parse_dso(DSO)},
        cp.parse_plt_relocs(RELOCS),
    )
    # No import pins an ordinal of this module, so exports stay numbered.
    assert resolver.entry(gles + 0x20) == "GLESv2#1+0x10"
    assert resolver.entry(gles + 0x34) == "GLESv2#7+0x4"
    assert resolver.place(gles + 0x40, 0x100) == "[glBindTexture]"
    _, flat, _ = cp.summarize(records, resolver, start_s=5, end_s=6)
    assert flat["gpu"]["[glBindTexture]"] == 500


def test_calibrated_names_follow_the_nearest_pin():
    dso = {0: {1: "a", 2: "b", 3: "c", 4: "d", 5: "e"}}
    # Firmware ordinal = dso index + 1 below ordinal 4, + 0 from there on.
    exports = [(0, 2, 0x10), (0, 3, 0x20), (0, 4, 0x30), (0, 5, 0x40)]
    imports = {0x10: "a", 0x40: "e"}
    names = cp.calibrated_names(exports, imports, dso)
    assert names[(0, 3)] == "~b"
    assert names[(0, 5)] == "~e"
