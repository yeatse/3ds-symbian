"""Applies <game>.patch to an image the way the runtime will, for verification.

The runtime owns the real trampoline layout; this model only fixes what the
format promises: every patch becomes one equal-length ARM B/BL into the
trampoline area that starts at the page-aligned image end.
"""

from patch_format import ORIG_IMAGE_BASE, PatchEntry, PatchType

TRAMPOLINE_AREA_SIZE = 0x40000
_SLOT = 16

_REGION = {
    PatchType.SVC_INLINE_BL: 0x0000,
    PatchType.SVC_WRAPPER_B: 0x0800,
    PatchType.TLS_INLINE_BL: 0x1000,
    PatchType.TLS_TAIL_B: 0x1000,  # the same per-register stub serves both
    PatchType.TLS_SITE_B: 0x2000,  # one stub per site, in img_offset order
    PatchType.REGION_BASE_SITE: 0x2000,
    PatchType.REGION_IMM_SITE: 0x2000,
}
_LINK = {
    PatchType.SVC_INLINE_BL: True,
    PatchType.SVC_WRAPPER_B: False,
    PatchType.TLS_INLINE_BL: True,
    PatchType.TLS_TAIL_B: False,
    PatchType.TLS_SITE_B: False,
    PatchType.REGION_BASE_SITE: False,
    PatchType.REGION_IMM_SITE: False,
}
PER_SITE = (
    PatchType.TLS_SITE_B,
    PatchType.REGION_BASE_SITE,
    PatchType.REGION_IMM_SITE,
)
_SITE_SIZE = {PatchType.REGION_IMM_SITE: 32}


def trampoline_address(
    image_end: int, entry: PatchEntry, entries: list[PatchEntry]
) -> int:
    if entry.type in PER_SITE:
        offset = sum(
            _SITE_SIZE.get(e.type, _SLOT)
            for e in entries
            if e.type in PER_SITE and e.img_offset < entry.img_offset
        )
        return image_end + _REGION[entry.type] + offset
    return image_end + _REGION[entry.type] + entry.arg0 * _SLOT


def tls_site_stub(site: int, stub: int, rd: int) -> list[int]:
    """Rd = SP with the low 18 bits cleared, then back to the next insn."""
    return [
        0xE3C00000 | 13 << 16 | rd << 12 | 0xBFF,  # bic rd, sp, #0x3fc00
        0xE3C00000 | rd << 16 | rd << 12 | 0xFFF,  # bic rd, rd, #0x3fc
        encode_branch(stub + 8, site + 4, link=False),
    ]


def region_base_stub(site: int, stub: int, rd: int, base: int) -> list[int]:
    """Rd = host region base from the literal after the branch back."""
    return [
        0xE59F0000 | rd << 12,  # ldr rd, [pc]  (stub + 8)
        encode_branch(stub + 4, site + 4, link=False),
        base,
    ]


def region_imm_stub(
    site: int, stub: int, word: int, scratch: int, value: int
) -> list[int]:
    """The data-processing instruction at `site` with its immediate replaced
    by `value`, loaded into a scratch register saved around it."""
    return [
        0xE92D0000 | 1 << scratch,  # push {scratch}
        0xE59F0008 | scratch << 12,  # ldr scratch, [pc, #8]  (stub + 20)
        0xE0000000 | (word & 0x0DFFF000) | scratch,  # op ..., scratch
        0xE8BD0000 | 1 << scratch,  # pop {scratch}; flags untouched
        encode_branch(stub + 16, site + 4, link=False),
        value,
    ]


def region_imm_value(word: int, base: int, size: int, host_base: int) -> int:
    """The immediate of `word` moved from the original region to the host one."""
    rotate = ((word >> 8) & 0xF) * 2
    imm = word & 0xFF
    value = ((imm >> rotate) | (imm << (32 - rotate))) & 0xFFFFFFFF if rotate else imm
    delta = host_base - base
    if (value - base) & 0xFFFFFFFF <= size:
        return (value + delta) & 0xFFFFFFFF
    if (-value - base) & 0xFFFFFFFF <= size:
        return (value - delta) & 0xFFFFFFFF
    raise ValueError(f"{value:#x} is not a region constant")


def encode_branch(site: int, target: int, link: bool, cond: int = 0xE) -> int:
    offset = target - (site + 8)
    if offset % 4 or not -(1 << 25) <= offset < (1 << 25):
        raise ValueError(f"branch from {site:#x} to {target:#x} out of range")
    return (
        (cond << 28)
        | ((0xB if link else 0xA) << 24)
        | ((offset >> 2) & 0xFFFFFF)
    )


def apply_patches(
    image: bytes, image_end: int, entries: list[PatchEntry]
) -> bytes:
    patched = bytearray(image)
    for entry in entries:
        site = ORIG_IMAGE_BASE + entry.img_offset
        word = encode_branch(
            site,
            trampoline_address(image_end, entry, entries),
            _LINK[entry.type],
            entry.cond,
        )
        patched[entry.img_offset : entry.img_offset + 4] = word.to_bytes(
            4, "little"
        )
    return bytes(patched)
