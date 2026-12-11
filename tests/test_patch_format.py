import pytest

from patch_format import (
    FormatError,
    PatchEntry,
    PatchType,
    Region,
    RelocEntry,
    RelocType,
    read_patch,
    read_reloc,
    write_patch,
    write_reloc,
)


def test_reloc_round_trip(tmp_path):
    path = tmp_path / "oot3d.reloc"
    entries = [
        RelocEntry(0x40, RelocType.SHARED_CONFIG, 0x10),
        RelocEntry(0x8, RelocType.IMG_DELTA),
        RelocEntry(0x80, RelocType.REGION_BASE, 0x180000, Region.VRAM),
    ]
    write_reloc(path, 0x5CE000, entries)
    assert path.stat().st_size == 20 + 3 * 12
    assert path.read_bytes()[:4] == b"ORLC"
    assert read_reloc(path) == (0x5CE000, sorted(entries))


def test_patch_round_trip(tmp_path):
    path = tmp_path / "oot3d.patch"
    entries = [
        PatchEntry(0x100, PatchType.TLS_INLINE_BL, 3, 0x0),
        PatchEntry(0x10, PatchType.SVC_WRAPPER_B, 0x32),
        PatchEntry(0x200, PatchType.TLS_SITE_B, 4, 0x1),
        PatchEntry(0x204, PatchType.REGION_BASE_SITE, 0, arg1=Region.MAP),
        PatchEntry(0x208, PatchType.REGION_IMM_SITE, 2, arg1=Region.LINEAR),
    ]
    write_patch(path, entries)
    assert path.stat().st_size == 12 + 5 * 8
    assert path.read_bytes()[:4] == b"OPTC"
    assert read_patch(path) == sorted(entries)


@pytest.mark.parametrize(
    "entries",
    [
        [RelocEntry(0x2, RelocType.IMG_DELTA)],
        [RelocEntry(0x4, RelocType.IMG_DELTA, addend=1)],
        [RelocEntry(0x4, RelocType.IMG_DELTA)] * 2,
        [RelocEntry(0x4, RelocType.REGION_BASE, 0, 9)],
        [RelocEntry(0x4, RelocType.SHARED_PAGE, 0, Region.VRAM)],
    ],
)
def test_reloc_rejects_invalid(tmp_path, entries):
    with pytest.raises(FormatError):
        write_reloc(tmp_path / "x", 0x5CE000, entries)


def test_patch_rejects_bad_arg1(tmp_path):
    with pytest.raises(FormatError):
        write_patch(tmp_path / "x", [PatchEntry(0, PatchType.REGION_BASE_SITE, 0, arg1=9)])
    with pytest.raises(FormatError):
        write_patch(tmp_path / "x", [PatchEntry(0, PatchType.TLS_SITE_B, 0, arg1=1)])
    with pytest.raises(FormatError):  # the heap has no checked size
        write_patch(
            tmp_path / "x",
            [PatchEntry(0, PatchType.REGION_IMM_SITE, 0, arg1=Region.APP_HEAP)],
        )


def test_patch_rejects_bad_register(tmp_path):
    with pytest.raises(FormatError):
        write_patch(tmp_path / "x", [PatchEntry(0, PatchType.TLS_TAIL_B, 13)])
    with pytest.raises(FormatError):
        write_patch(tmp_path / "x", [PatchEntry(0, PatchType.TLS_SITE_B, 13)])


def test_truncated_file_is_an_error(tmp_path):
    path = tmp_path / "oot3d.patch"
    write_patch(path, [PatchEntry(0, PatchType.SVC_WRAPPER_B, 1)])
    path.write_bytes(path.read_bytes()[:-1])
    with pytest.raises(FormatError):
        read_patch(path)
