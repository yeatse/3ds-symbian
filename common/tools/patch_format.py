"""Reads and writes <game>.reloc / <game>.patch.

Mirrors runtime/src/patch_format.h exactly; keep both in step.
"""

import enum
import struct
from dataclasses import dataclass
from pathlib import Path

RELOC_MAGIC = 0x434C524F  # 'ORLC'
PATCH_MAGIC = 0x4354504F  # 'OPTC'
FORMAT_VERSION = 6
ORIG_IMAGE_BASE = 0x00100000

_RELOC_HEADER = struct.Struct("<5I")
_RELOC_ENTRY = struct.Struct("<IIBB2x")
_PATCH_HEADER = struct.Struct("<3I")
_PATCH_ENTRY = struct.Struct("<IBBBB")


class RelocType(enum.IntEnum):
    IMG_DELTA = 1
    SHARED_CONFIG = 2
    SHARED_PAGE = 3
    REGION_BASE = 4


class PatchType(enum.IntEnum):
    SVC_WRAPPER_B = 1
    SVC_INLINE_BL = 2
    TLS_TAIL_B = 3
    TLS_INLINE_BL = 4
    TLS_SITE_B = 5
    REGION_BASE_SITE = 6
    REGION_IMM_SITE = 7


class Region(enum.IntEnum):
    """Fixed 3DS address regions the SDK sets up with immediates."""

    APP_HEAP = 0  # 0x08000000, the application heap
    MAP = 1  # 0x10000000, where MapMemoryBlock addresses are allocated
    AUX = 2  # 0x0E000000, a second SDK address region
    VRAM = 3  # 0x1F000000, 6 MB the CPU also reads
    LINEAR = 4  # 0x14000000, linear (physically contiguous) memory


REGION_BASES = {
    Region.APP_HEAP: 0x08000000,
    Region.MAP: 0x10000000,
    Region.AUX: 0x0E000000,
    Region.VRAM: 0x1F000000,
    Region.LINEAR: 0x14000000,
}

# Sizes code compares against; REGION_IMM_SITE needs one.
REGION_SIZES = {
    Region.MAP: 0x04000000,
    Region.AUX: 0x02000000,
    Region.VRAM: 0x00600000,
    Region.LINEAR: 0x08000000,
}


@dataclass(frozen=True, order=True)
class RelocEntry:
    img_offset: int
    type: RelocType
    addend: int = 0
    region: int = 0  # Region for REGION_BASE, otherwise 0


@dataclass(frozen=True, order=True)
class PatchEntry:
    img_offset: int
    type: PatchType
    arg0: int
    cond: int = 0xE
    arg1: int = 0  # Region for REGION_BASE_SITE / REGION_IMM_SITE, otherwise 0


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
        valid_region = (
            entry.region in REGION_BASES
            if entry.type == RelocType.REGION_BASE
            else entry.region == 0
        )
        if not valid_region:
            raise FormatError(
                f"invalid region {entry.region} for {entry.type.name}"
            )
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
        data += _RELOC_ENTRY.pack(
            entry.img_offset, entry.addend, entry.type, entry.region
        )
    path.write_bytes(data)


def read_reloc(path: Path) -> tuple[int, list[RelocEntry]]:
    data = path.read_bytes()
    magic, version, base, end, count = _unpack(_RELOC_HEADER, data, 0)
    if magic != RELOC_MAGIC or version != FORMAT_VERSION:
        raise FormatError(f"not a version {FORMAT_VERSION} <game>.reloc")
    if base != ORIG_IMAGE_BASE:
        raise FormatError(f"unexpected image base {base:#x}")
    entries = []
    for index in range(count):
        offset = _RELOC_HEADER.size + index * _RELOC_ENTRY.size
        img_offset, addend, kind, region = _unpack(_RELOC_ENTRY, data, offset)
        entries.append(RelocEntry(img_offset, RelocType(kind), addend, region))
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
            PatchType.REGION_BASE_SITE,
            PatchType.REGION_IMM_SITE,
        ):
            if not 0 <= entry.arg0 <= 12:
                raise FormatError(f"invalid register r{entry.arg0}")
        if entry.type == PatchType.REGION_BASE_SITE:
            valid_arg1 = entry.arg1 in REGION_BASES
        elif entry.type == PatchType.REGION_IMM_SITE:
            valid_arg1 = entry.arg1 in REGION_SIZES
        else:
            valid_arg1 = entry.arg1 == 0
        if not valid_arg1:
            raise FormatError(f"invalid arg1 {entry.arg1} for {entry.type.name}")
        data += _PATCH_ENTRY.pack(
            entry.img_offset, entry.type, entry.arg0, entry.cond, entry.arg1
        )
    path.write_bytes(data)


def read_patch(path: Path) -> list[PatchEntry]:
    data = path.read_bytes()
    magic, version, count = _unpack(_PATCH_HEADER, data, 0)
    if magic != PATCH_MAGIC or version != FORMAT_VERSION:
        raise FormatError(f"not a version {FORMAT_VERSION} <game>.patch")
    entries = []
    for index in range(count):
        offset = _PATCH_HEADER.size + index * _PATCH_ENTRY.size
        img_offset, kind, arg0, cond, arg1 = _unpack(_PATCH_ENTRY, data, offset)
        entries.append(PatchEntry(img_offset, PatchType(kind), arg0, cond, arg1))
    _expect_size(data, _PATCH_HEADER.size + count * _PATCH_ENTRY.size)
    return entries


def _unpack(layout: struct.Struct, data: bytes, offset: int) -> tuple:
    if offset + layout.size > len(data):
        raise FormatError("truncated metadata")
    return layout.unpack_from(data, offset)


def _expect_size(data: bytes, size: int):
    if len(data) != size:
        raise FormatError(f"expected {size} bytes, found {len(data)}")
