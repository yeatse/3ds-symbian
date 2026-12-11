"""Reads and writes oot3d.reloc / oot3d.patch.

Mirrors runtime/src/patch_format.h exactly; keep both in step.
"""

import enum
import struct
from dataclasses import dataclass
from pathlib import Path

RELOC_MAGIC = 0x434C524F  # 'ORLC'
PATCH_MAGIC = 0x4354504F  # 'OPTC'
FORMAT_VERSION = 3
ORIG_IMAGE_BASE = 0x00100000

_RELOC_HEADER = struct.Struct("<5I")
_RELOC_ENTRY = struct.Struct("<IIB3x")
_PATCH_HEADER = struct.Struct("<3I")
_PATCH_ENTRY = struct.Struct("<IBBBx")


class RelocType(enum.IntEnum):
    IMG_DELTA = 1
    SHARED_CONFIG = 2
    SHARED_PAGE = 3
    APP_HEAP_BASE = 4


class PatchType(enum.IntEnum):
    SVC_WRAPPER_B = 1
    SVC_INLINE_BL = 2
    TLS_TAIL_B = 3
    TLS_INLINE_BL = 4
    TLS_SITE_B = 5
    HEAP_BASE_SITE = 6


@dataclass(frozen=True, order=True)
class RelocEntry:
    img_offset: int
    type: RelocType
    addend: int = 0


@dataclass(frozen=True, order=True)
class PatchEntry:
    img_offset: int
    type: PatchType
    arg0: int
    cond: int = 0xE


class FormatError(ValueError):
    """Raised for malformed metadata; callers must not ignore it."""


def write_reloc(path: Path, orig_img_end: int, entries: list[RelocEntry]):
    entries = sorted(entries)
    offsets = [entry.img_offset for entry in entries]
    if len(set(offsets)) != len(offsets):
        raise FormatError("duplicate relocation offset")
    for entry in entries:
        if entry.img_offset % 4:
            raise FormatError(f"unaligned relocation {entry.img_offset:#x}")
        if entry.type == RelocType.IMG_DELTA and entry.addend:
            raise FormatError("REL_IMG_DELTA takes no addend")
    data = bytearray(
        _RELOC_HEADER.pack(
            RELOC_MAGIC,
            FORMAT_VERSION,
            ORIG_IMAGE_BASE,
            orig_img_end,
            len(entries),
        )
    )
    for entry in entries:
        data += _RELOC_ENTRY.pack(entry.img_offset, entry.addend, entry.type)
    path.write_bytes(data)


def read_reloc(path: Path) -> tuple[int, list[RelocEntry]]:
    data = path.read_bytes()
    magic, version, base, end, count = _unpack(_RELOC_HEADER, data, 0)
    if magic != RELOC_MAGIC or version != FORMAT_VERSION:
        raise FormatError(f"not a version {FORMAT_VERSION} oot3d.reloc")
    if base != ORIG_IMAGE_BASE:
        raise FormatError(f"unexpected image base {base:#x}")
    entries = []
    for index in range(count):
        offset = _RELOC_HEADER.size + index * _RELOC_ENTRY.size
        img_offset, addend, kind = _unpack(_RELOC_ENTRY, data, offset)
        entries.append(RelocEntry(img_offset, RelocType(kind), addend))
    _expect_size(data, _RELOC_HEADER.size + count * _RELOC_ENTRY.size)
    return end, entries


def write_patch(path: Path, entries: list[PatchEntry]):
    entries = sorted(entries)
    offsets = [entry.img_offset for entry in entries]
    if len(set(offsets)) != len(offsets):
        raise FormatError("duplicate patch offset")
    data = bytearray(
        _PATCH_HEADER.pack(PATCH_MAGIC, FORMAT_VERSION, len(entries))
    )
    for entry in entries:
        if entry.img_offset % 4:
            raise FormatError(f"unaligned patch {entry.img_offset:#x}")
        if not 0 <= entry.cond <= 0xE:
            raise FormatError(f"invalid condition {entry.cond:#x}")
        if entry.type in (
            PatchType.TLS_TAIL_B,
            PatchType.TLS_INLINE_BL,
            PatchType.TLS_SITE_B,
            PatchType.HEAP_BASE_SITE,
        ):
            if not 0 <= entry.arg0 <= 12:
                raise FormatError(f"invalid destination register r{entry.arg0}")
        data += _PATCH_ENTRY.pack(
            entry.img_offset, entry.type, entry.arg0, entry.cond
        )
    path.write_bytes(data)


def read_patch(path: Path) -> list[PatchEntry]:
    data = path.read_bytes()
    magic, version, count = _unpack(_PATCH_HEADER, data, 0)
    if magic != PATCH_MAGIC or version != FORMAT_VERSION:
        raise FormatError(f"not a version {FORMAT_VERSION} oot3d.patch")
    entries = []
    for index in range(count):
        offset = _PATCH_HEADER.size + index * _PATCH_ENTRY.size
        img_offset, kind, arg0, cond = _unpack(_PATCH_ENTRY, data, offset)
        entries.append(PatchEntry(img_offset, PatchType(kind), arg0, cond))
    _expect_size(data, _PATCH_HEADER.size + count * _PATCH_ENTRY.size)
    return entries


def _unpack(layout: struct.Struct, data: bytes, offset: int) -> tuple:
    if offset + layout.size > len(data):
        raise FormatError("truncated metadata")
    return layout.unpack_from(data, offset)


def _expect_size(data: bytes, size: int):
    if len(data) != size:
        raise FormatError(f"expected {size} bytes, found {len(data)}")
