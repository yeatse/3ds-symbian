"""Applies oot3d.patch to an image the way the runtime will, for verification.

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
}
_LINK = {
    PatchType.SVC_INLINE_BL: True,
    PatchType.SVC_WRAPPER_B: False,
    PatchType.TLS_INLINE_BL: True,
    PatchType.TLS_TAIL_B: False,
}


def trampoline_address(image_end: int, entry: PatchEntry) -> int:
    return image_end + _REGION[entry.type] + entry.arg0 * _SLOT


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
            trampoline_address(image_end, entry),
            _LINK[entry.type],
            entry.cond,
        )
        patched[entry.img_offset : entry.img_offset + 4] = word.to_bytes(
            4, "little"
        )
    return bytes(patched)
