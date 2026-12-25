"""The analyzer's result for CTR-P-AQEW, pinned to the audited one."""

import hashlib
import struct
from pathlib import Path

import pytest
from analyze_codebin import analyze, load_image
from codebin import reviewed
from patch_format import ORIG_IMAGE_BASE, RelocType

GAME = Path(__file__).resolve().parents[1] / "local_assets" / "game"


def _offset(address):
    return address - ORIG_IMAGE_BASE


@pytest.mark.skipif(
    not (GAME / "code.bin").exists(), reason="game files are not present"
)
def test_relocations():
    """Check the exact change from v6 and all known actor and jump targets."""
    layout, code = load_image(GAME)
    _, dis, found = analyze(layout, code)
    words = reviewed.for_image(code)
    assert words.game == "oot3d"
    slots = {
        ORIG_IMAGE_BASE + r.img_offset
        for r in found.relocations
        if r.type == RelocType.IMG_DELTA
    }
    assert len(found.patches) == 406
    assert len(found.relocations) == 34202 and len(slots) == 34188
    assert len(dis.pointer_tables) == 5718
    assert set(dis.pointer_tables) <= slots
    assert words.callbacks.keys() <= slots
    assert slots.isdisjoint(words.data)
    assert {
        p.addr for p in found.pointers if p.reason.startswith(reviewed.DATA_REASON)
    } == words.data.keys()
    assert {0x54A998, 0x5261C8, 0x526AF0, 0x39A328, 0x183654} <= slots
    # Reversing the reviewed edits must reproduce every original IMG_DELTA.
    original = (slots - words.callbacks.keys()) | words.data.keys()
    digest = hashlib.sha256(
        b"".join(struct.pack("<I", a) for a in sorted(original))
    )
    assert digest.hexdigest() == (
        "a46068dcc78def6e0287cbf22c1bda5b5f9450b48b5acc95c54cecd9dcda48f2"
    )

    def word(va):
        return struct.unpack_from("<I", code, _offset(va))[0]

    # The base destructor is a single BX LR. The next vtable slot is null.
    assert word(0x2E5870) == 0x4F4A44
    assert word(0x4F4A44) == 0x2F1468 and word(0x2F1468) == 0xE12FFF1E
    assert {0x2E5870, 0x4F4A44, 0x4F4B74, 0x4F4D4C} <= slots
    assert word(0x4F4A48) == 0 and 0x4F4A48 not in slots

    callbacks = set()
    for index in range(475):
        slot = 0x5184AC + 32 * index + 20
        profile = word(slot)
        if profile:
            assert slot in slots
            callbacks.update(
                a for a in range(profile + 16, profile + 32, 4) if word(a)
            )
    assert len(callbacks) == 1654 and callbacks <= slots


def test_reviewed_words():
    _, words = reviewed.load("oot3d")
    assert len(words.data) == 247 and len(words.callbacks) == 7
    assert words.callbacks.keys().isdisjoint(words.data)
    assert all(a % 4 == 0 for a in (*words.data, *words.callbacks))
    assert reviewed.for_image(bytes(4624384)).game is None
