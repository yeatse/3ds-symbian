"""M1 analyzer: a hand-assembled image with one case per rule, plus the gate.

The gate applies every patch and checks with Capstone
that each patched word is an equal-length ARM B/BL that keeps the original
condition and lands in the trampoline area. Per-site TLS stubs must compute
Rd from SP and branch back to the instruction after the site.
"""

import hashlib
import struct
from pathlib import Path

import pytest
from analyze_codebin import analyze, load_image
from capstone import CS_ARCH_ARM, CS_MODE_ARM, Cs
from capstone.arm import (
    ARM_INS_B,
    ARM_INS_BL,
    ARM_OP_IMM,
    ARM_REG_R0,
    ARM_REG_SP,
)
from codebin import aqew
from codebin.patching import (
    TRAMPOLINE_AREA_SIZE,
    apply_patches,
    region_base_stub,
    region_imm_stub,
    region_imm_value,
    tls_site_stub,
    trampoline_address,
)
from patch_format import (
    ORIG_IMAGE_BASE,
    PatchEntry,
    PatchType,
    Region,
    RelocEntry,
    RelocType,
)

TEXT = 0x100000
RODATA = 0x101000
DATA = 0x102000
IMAGE_END = 0x103000
GAME = Path(__file__).resolve().parents[1] / "local_assets" / "game"

PUSH_R4_LR = 0xE92D4010
POP_R4_PC = 0xE8BD8010
POP_R4_LR = 0xE8BD4010
BX_LR = 0xE12FFF1E


def bl(site: int, target: int) -> int:
    return 0xEB000000 | (((target - site - 8) >> 2) & 0xFFFFFF)


def mrc_tls(rd: int) -> int:
    return 0xEE1D0F70 | rd << 12


def svc(number: int, cond: int = 0xE) -> int:
    return cond << 28 | 0x0F000000 | number


# Code pointers stored in data keep bits 8-15 non-zero, as almost all real ones do.
PIC_LOADER = TEXT + 0x1A0
# Startup grows the heap, then hands the allocator MOV-immediate 0x08000000.
HEAP_INIT, HEAP_GROW, CONTROL_MEMORY, FLAG_TEST, REGION_INIT = (
    TEXT + off for off in (0x1C0, 0x1E0, 0x200, 0x220, 0x230)
)
MOV_R0_HEAP = 0xE3A00302  # mov r0, #0x8000000
# IPC request: the header literal happens to fall inside .rodata.
IPC_CALL = TEXT + 0x240
# VRAM bank lookup: a bank address literal, or the VRAM base as an immediate.
VRAM_BANK = TEXT + 0x260
# Pointer classification by fixed ranges, and a lone compare left alone.
RANGE_CHECK = TEXT + 0x280
# Table dispatch with a halfword store, a VFP store and a push between the
# compare and the jump.
JUMP_TABLE = TEXT + 0x2A0
MAIN, WRAPPER, TLS_GETTER, LEAF_MRC, TAIL_SVC = (
    TEXT + off for off in (0x000, 0x040, 0x160, 0x070, 0x180)
)

CODE = {
    MAIN + 0x00: PUSH_R4_LR,
    MAIN + 0x04: bl(MAIN + 0x04, WRAPPER),
    MAIN + 0x08: bl(MAIN + 0x08, TLS_GETTER),
    MAIN + 0x0C: bl(MAIN + 0x0C, LEAF_MRC),
    MAIN + 0x10: svc(0x32),  # LR saved by the push: inline BL
    MAIN + 0x14: mrc_tls(4),
    MAIN + 0x18: 0xE59F0010,  # ldr r0, [pc, #0x10] -> 0x100030
    MAIN + 0x1C: svc(0x0A, cond=0x1),  # svcne
    MAIN + 0x20: 0xE59F1010,  # ldr r1, [pc, #0x10] -> 0x100038
    MAIN + 0x24: POP_R4_PC,
    MAIN + 0x30: DATA,  # image pointer
    MAIN + 0x38: 0x1FF80004,  # shared config page + 4
    # Leaf SDK wrapper that writes an out-parameter: LR live at the SVC.
    WRAPPER + 0x00: 0xE52D0004,  # str r0, [sp, #-4]!
    WRAPPER + 0x04: svc(0x35),
    WRAPPER + 0x08: 0xE59D2000,  # ldr r2, [sp]
    WRAPPER + 0x0C: 0xE5821000,  # str r1, [r2]
    WRAPPER + 0x10: 0xE28DD004,  # add sp, sp, #4
    WRAPPER + 0x14: BX_LR,
    TLS_GETTER + 0x0: mrc_tls(0),
    TLS_GETTER + 0x4: BX_LR,
    # LR live after an inline MRC: per-site stub.
    LEAF_MRC + 0x0: mrc_tls(0),
    LEAF_MRC + 0x4: 0xE2800004,  # add r0, r0, #4
    LEAF_MRC + 0x8: BX_LR,
    # Reached only through a data pointer; `svc; bx lr` after the epilogue.
    TAIL_SVC + 0x00: PUSH_R4_LR,
    TAIL_SVC + 0x04: bl(TAIL_SVC + 0x04, TLS_GETTER),
    TAIL_SVC + 0x08: POP_R4_LR,
    TAIL_SVC + 0x0C: svc(0x09),
    TAIL_SVC + 0x10: BX_LR,
    RODATA + 0x0: DATA + 4,
    RODATA + 0x4: MAIN + 0x30,  # IPC-header-like constant: a literal pool word
    DATA + 0x00: TLS_GETTER,  # code pointer
    DATA + 0x04: TEXT + 0x30,  # 16-bit pair run: text, not a pointer
    DATA + 0x08: 0x00410042,
    DATA + 0x0C: TEXT + 0x41,  # odd value into ARM code
    DATA + 0x10: TAIL_SVC,
    DATA + 0x14: PIC_LOADER,
    # Position-independent load: the literal is an offset from PC.
    PIC_LOADER + 0x0: 0xE59F4008,  # ldr r4, [pc, #8] -> +0x10
    PIC_LOADER + 0x4: 0xE08F4004,  # add r4, pc, r4
    PIC_LOADER + 0x8: 0xE5940000,  # ldr r0, [r4]
    PIC_LOADER + 0xC: BX_LR,
    PIC_LOADER + 0x10: WRAPPER,  # looks like a code pointer
    DATA + 0x18: MAIN + 0x14,  # constant that lands mid-function
    HEAP_INIT + 0x00: PUSH_R4_LR,
    HEAP_INIT + 0x04: bl(HEAP_INIT + 0x04, HEAP_GROW),
    HEAP_INIT + 0x08: MOV_R0_HEAP,
    HEAP_INIT + 0x0C: bl(HEAP_INIT + 0x0C, REGION_INIT),
    HEAP_INIT + 0x10: POP_R4_PC,
    HEAP_GROW + 0x0: PUSH_R4_LR,
    HEAP_GROW + 0x4: bl(HEAP_GROW + 0x4, CONTROL_MEMORY),
    HEAP_GROW + 0x8: POP_R4_PC,
    CONTROL_MEMORY + 0x00: 0xE52D0004,  # str r0, [sp, #-4]!
    CONTROL_MEMORY + 0x04: svc(0x01),
    CONTROL_MEMORY + 0x08: 0xE59D2000,  # ldr r2, [sp]
    CONTROL_MEMORY + 0x0C: 0xE5821000,  # str r1, [r2]
    CONTROL_MEMORY + 0x10: 0xE28DD004,  # add sp, sp, #4
    CONTROL_MEMORY + 0x14: BX_LR,
    # The same immediate as a flag, away from any heap call: left alone.
    FLAG_TEST + 0x0: PUSH_R4_LR,
    FLAG_TEST + 0x4: MOV_R0_HEAP,
    FLAG_TEST + 0x8: bl(FLAG_TEST + 0x8, TLS_GETTER),
    FLAG_TEST + 0xC: POP_R4_PC,
    # SDK region allocator set-up: base and size, then the init call.
    REGION_INIT + 0x0: 0xE3A02301,  # mov r2, #0x4000000
    REGION_INIT + 0x4: 0xE3A01201,  # mov r1, #0x10000000
    REGION_INIT + 0x8: 0xEAFFFFC8,  # b TLS_GETTER (0x100160)
    DATA + 0x1C: IPC_CALL,
    IPC_CALL + 0x00: PUSH_R4_LR,
    IPC_CALL + 0x04: mrc_tls(4),
    IPC_CALL + 0x08: 0xE59F1008,  # ldr r1, [pc, #8] -> +0x18
    IPC_CALL + 0x0C: 0xE5A41080,  # str r1, [r4, #0x80]!
    IPC_CALL + 0x10: POP_R4_PC,
    IPC_CALL + 0x18: RODATA + 0x8,
    DATA + 0x20: VRAM_BANK,
    VRAM_BANK + 0x00: PUSH_R4_LR,
    VRAM_BANK + 0x04: 0xE3500000,  # cmp r0, #0
    VRAM_BANK + 0x08: 0x159F0004,  # ldrne r0, [pc, #4] -> +0x14
    VRAM_BANK + 0x0C: 0x03A0041F,  # moveq r0, #0x1F000000
    VRAM_BANK + 0x10: POP_R4_PC,
    VRAM_BANK + 0x14: 0x1F180000,
    DATA + 0x24: RANGE_CHECK,
    RANGE_CHECK + 0x00: PUSH_R4_LR,
    RANGE_CHECK + 0x04: 0xE280C4E1,  # add ip, r0, #0xe1000000
    RANGE_CHECK + 0x08: 0xE35C0606,  # cmp ip, #0x600000
    RANGE_CHECK + 0x0C: 0xE3510414,  # cmp r1, #0x14000000
    RANGE_CHECK + 0x10: 0xE351041C,  # cmp r1, #0x1c000000
    RANGE_CHECK + 0x14: 0xE3520414,  # cmp r2, #0x14000000 (no upper bound)
    RANGE_CHECK + 0x18: POP_R4_PC,
    DATA + 0x28: JUMP_TABLE,
    JUMP_TABLE + 0x00: 0xE3510002,  # cmp r1, #2
    JUMP_TABLE + 0x04: 0xE1C41AB8,  # strh r1, [r4, #0xa8]
    JUMP_TABLE + 0x08: 0xED8D0A00,  # vstr s0, [sp]
    JUMP_TABLE + 0x0C: PUSH_R4_LR,
    JUMP_TABLE + 0x10: 0x379FF101,  # ldrlo pc, [pc, r1, lsl #2]
    JUMP_TABLE + 0x14: POP_R4_PC,
    JUMP_TABLE + 0x18: JUMP_TABLE + 0x20,
    JUMP_TABLE + 0x1C: JUMP_TABLE + 0x24,
    JUMP_TABLE + 0x20: POP_R4_PC,
    JUMP_TABLE + 0x24: POP_R4_PC,
}


def synthetic_layout() -> dict:
    def segment(address: int, size: int) -> dict:
        return {"address": address, "pages": 1, "size": size}

    return {
        "text": segment(TEXT, 0x2D0),
        "rodata": segment(RODATA, 0x10),
        "data": segment(DATA, 0x2C),
        "bss_size": 0,
        "image_end": IMAGE_END,
    }


def synthetic_image() -> bytes:
    image = bytearray(IMAGE_END - ORIG_IMAGE_BASE)
    for addr, word in CODE.items():
        struct.pack_into("<I", image, addr - ORIG_IMAGE_BASE, word)
    return bytes(image)


@pytest.fixture(scope="module")
def synthetic():
    image = synthetic_image()
    _, dis, found = analyze(synthetic_layout(), image)
    return image, dis, found


def off(addr: int) -> int:
    return addr - ORIG_IMAGE_BASE


def test_patches_follow_lr_liveness(synthetic):
    _, _, found = synthetic
    assert found.patches == sorted(
        [
            PatchEntry(off(MAIN + 0x10), PatchType.SVC_INLINE_BL, 0x32),
            PatchEntry(off(MAIN + 0x14), PatchType.TLS_INLINE_BL, 4),
            PatchEntry(off(MAIN + 0x1C), PatchType.SVC_INLINE_BL, 0x0A, 0x1),
            PatchEntry(off(WRAPPER), PatchType.SVC_WRAPPER_B, 0x35),
            PatchEntry(off(TLS_GETTER), PatchType.TLS_TAIL_B, 0),
            PatchEntry(off(TAIL_SVC + 0x0C), PatchType.SVC_WRAPPER_B, 0x09),
            PatchEntry(off(LEAF_MRC), PatchType.TLS_SITE_B, 0),
            PatchEntry(off(CONTROL_MEMORY), PatchType.SVC_WRAPPER_B, 0x01),
            PatchEntry(off(HEAP_INIT + 0x08), PatchType.REGION_BASE_SITE, 0),
            PatchEntry(off(IPC_CALL + 0x04), PatchType.TLS_INLINE_BL, 4),
            PatchEntry(
                off(VRAM_BANK + 0x0C), PatchType.REGION_BASE_SITE, 0, 0x0, Region.VRAM
            ),
            PatchEntry(
                off(RANGE_CHECK + 0x04), PatchType.REGION_IMM_SITE, 1, 0xE, Region.VRAM
            ),
            PatchEntry(
                off(RANGE_CHECK + 0x0C), PatchType.REGION_IMM_SITE, 2, 0xE, Region.LINEAR
            ),
            PatchEntry(
                off(RANGE_CHECK + 0x10), PatchType.REGION_IMM_SITE, 2, 0xE, Region.LINEAR
            ),
            PatchEntry(
                off(REGION_INIT + 0x4), PatchType.REGION_BASE_SITE, 1, arg1=Region.MAP
            ),
        ]
    )
    problems = [
        (s.insn.addr, s.problem)
        for s in found.mrc_sites + found.svc_sites
        if s.patch is None
    ]
    assert problems == []


def test_relocations_skip_text_and_odd_values(synthetic):
    _, _, found = synthetic
    assert found.relocations == sorted(
        [
            RelocEntry(off(MAIN + 0x30), RelocType.IMG_DELTA),
            RelocEntry(off(MAIN + 0x38), RelocType.SHARED_CONFIG, 4),
            RelocEntry(off(RODATA), RelocType.IMG_DELTA),
            RelocEntry(off(DATA), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x10), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x14), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x1C), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x20), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x24), RelocType.IMG_DELTA),
            RelocEntry(off(DATA + 0x28), RelocType.IMG_DELTA),
            RelocEntry(off(JUMP_TABLE + 0x18), RelocType.IMG_DELTA),
            RelocEntry(off(JUMP_TABLE + 0x1C), RelocType.IMG_DELTA),
            RelocEntry(
                off(VRAM_BANK + 0x14), RelocType.REGION_BASE, 0x180000, Region.VRAM
            ),
        ]
    )


def test_values_into_text_literals_are_constants(synthetic):
    _, _, found = synthetic
    reasons = {p.addr: p.reason for p in found.pointers}
    assert reasons[RODATA + 0x4] == "points into data inside .text"


def test_ipc_header_literals_are_constants(synthetic):
    _, _, found = synthetic
    reasons = {p.addr: p.reason for p in found.pointers}
    assert reasons[IPC_CALL + 0x18] == "IPC header stored to the TLS command buffer"


def test_undecoded_scan_is_clean(synthetic):
    _, _, found = synthetic
    assert found.undecoded_sites == []


def check_patched(image: bytes, image_end: int, patches: list[PatchEntry]):
    patched = apply_patches(image, image_end, patches)
    cs = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    cs.detail = True
    for entry in patches:
        site = ORIG_IMAGE_BASE + entry.img_offset
        word = patched[entry.img_offset : entry.img_offset + 4]
        insn = next(cs.disasm(word, site, 1), None)
        assert insn is not None and insn.size == 4, f"{site:#x} does not decode"
        link = entry.type in (PatchType.SVC_INLINE_BL, PatchType.TLS_INLINE_BL)
        assert insn.id == (
            ARM_INS_BL if link else ARM_INS_B
        ), f"{site:#x}: {insn.mnemonic}"
        assert (
            int.from_bytes(word, "little") >> 28 == entry.cond
        ), f"{site:#x}: condition lost"
        target = (
            insn.operands[0].imm
            if insn.operands[0].type == ARM_OP_IMM
            else None
        )
        assert (
            target is not None
            and image_end <= target < image_end + TRAMPOLINE_AREA_SIZE
        ), f"{site:#x} -> {target}"
        stub = trampoline_address(image_end, entry, patches)
        if entry.type == PatchType.TLS_SITE_B:
            check_site_stub(cs, site, stub, entry.arg0)
        elif entry.type == PatchType.REGION_BASE_SITE:
            check_region_stub(cs, site, stub, entry.arg0)
        elif entry.type == PatchType.REGION_IMM_SITE:
            word = int.from_bytes(image[entry.img_offset : entry.img_offset + 4], "little")
            check_region_imm_stub(cs, site, stub, word, entry.arg0)
    changed = [i for i in range(len(image)) if image[i] != patched[i]]
    assert {i & ~3 for i in changed} <= {e.img_offset for e in patches}


def check_site_stub(cs: Cs, site: int, stub: int, rd: int):
    words = tls_site_stub(site, stub, rd)
    code = b"".join(w.to_bytes(4, "little") for w in words)
    first, second, back = cs.disasm(code, stub)
    reg = ARM_REG_R0 + rd
    assert [i.mnemonic for i in (first, second, back)] == ["bic", "bic", "b"]
    assert [o.reg for o in first.operands[:2]] == [reg, ARM_REG_SP]
    assert [o.reg for o in second.operands[:2]] == [reg, reg]
    assert first.operands[2].imm == 0x3FC00
    assert second.operands[2].imm == 0x3FC
    assert back.operands[0].imm == site + 4 and words[2] >> 28 == 0xE


def check_region_stub(cs: Cs, site: int, stub: int, rd: int):
    words = region_base_stub(site, stub, rd, 0x0BADF000)
    code = b"".join(w.to_bytes(4, "little") for w in words[:2])
    load, back = cs.disasm(code, stub)
    assert load.mnemonic == "ldr" and load.operands[0].reg == ARM_REG_R0 + rd
    assert stub + 8 + load.operands[1].mem.disp == stub + 8
    assert back.mnemonic == "b" and back.operands[0].imm == site + 4
    assert words[1] >> 28 == 0xE and words[2] == 0x0BADF000


def test_region_checks(synthetic):
    _, _, found = synthetic
    assert found.region_checks == [
        (RANGE_CHECK + 0x04, 0xE1000000, Region.VRAM, True),
        (RANGE_CHECK + 0x0C, 0x14000000, Region.LINEAR, True),
        (RANGE_CHECK + 0x10, 0x1C000000, Region.LINEAR, True),
        (RANGE_CHECK + 0x14, 0x14000000, Region.LINEAR, False),
    ]


def test_region_imm_values():
    host = 0x0DE4A000
    # add ip, r0, #-0x1F000000 -> add ip, r0, #-host
    assert region_imm_value(0xE280C4E1, 0x1F000000, 0x600000, host) == -host & 0xFFFFFFFF
    # cmp r1, #0x1C000000 -> cmp r1, #host + 0x8000000
    assert region_imm_value(0xE351041C, 0x14000000, 0x8000000, host) == host + 0x8000000


def check_region_imm_stub(cs: Cs, site: int, stub: int, word: int, scratch: int):
    words = region_imm_stub(site, stub, word, scratch, 0x0BADF000)
    code = b"".join(w.to_bytes(4, "little") for w in words[:5])
    push, load, op, pop, back = cs.disasm(code, stub)
    assert (push.mnemonic, pop.mnemonic) in (("push", "pop"), ("stmdb", "ldm"))
    assert push.writeback and pop.writeback
    assert load.mnemonic == "ldr" and load.operands[1].mem.disp == 8
    assert op.mnemonic == next(cs.disasm(word.to_bytes(4, "little"), site)).mnemonic
    assert op.operands[-1].reg == ARM_REG_R0 + scratch
    assert back.mnemonic == "b" and back.operands[0].imm == site + 4
    assert words[5] == 0x0BADF000


def test_region_immediates(synthetic):
    _, _, found = synthetic
    assert found.region_immediates == [
        (HEAP_INIT + 0x08, 0x08000000, Region.APP_HEAP),
        (FLAG_TEST + 0x4, 0x08000000, None),
        (REGION_INIT + 0x4, 0x10000000, Region.MAP),
        (VRAM_BANK + 0x0C, 0x1F000000, Region.VRAM),
    ]


def test_gate_synthetic(synthetic):
    image, _, found = synthetic
    check_patched(image, IMAGE_END, found.patches)


@pytest.mark.skipif(
    not (GAME / "code.bin").exists(), reason="game files are not present"
)
def test_gate_real_image():
    layout, code = load_image(GAME)
    image_end, dis, found = analyze(layout, code)
    svc_count = sum(1 for s in found.svc_sites if s.patch is not None)
    mrc_count = sum(1 for s in found.mrc_sites if s.patch is not None)
    assert svc_count > 200 and mrc_count > 100
    check_patched(code, image_end, found.patches)
    check_aqew_relocations(code, dis, found)


def check_aqew_relocations(code, dis, found):
    """Check the exact change from v6 and all known actor and jump targets."""
    assert aqew.matches(code)
    slots = {
        ORIG_IMAGE_BASE + r.img_offset
        for r in found.relocations
        if r.type == RelocType.IMG_DELTA
    }
    assert len(found.patches) == 406
    assert len(found.relocations) == 34202 and len(slots) == 34188
    assert len(dis.pointer_tables) == 5718
    assert set(dis.pointer_tables) <= slots
    assert aqew.CALLBACKS.keys() <= slots
    assert slots.isdisjoint(aqew.DATA)
    assert {
        p.addr for p in found.pointers if p.reason.startswith(aqew.DATA_REASON)
    } == aqew.DATA.keys()
    assert {0x54A998, 0x5261C8, 0x526AF0, 0x39A328, 0x183654} <= slots
    # Reversing the reviewed edits must reproduce every original IMG_DELTA.
    original = (slots - aqew.CALLBACKS.keys()) | aqew.DATA.keys()
    digest = hashlib.sha256(
        b"".join(struct.pack("<I", a) for a in sorted(original))
    )
    assert digest.hexdigest() == (
        "a46068dcc78def6e0287cbf22c1bda5b5f9450b48b5acc95c54cecd9dcda48f2"
    )

    def word(va):
        return struct.unpack_from("<I", code, off(va))[0]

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


def test_aqew_reviewed_sites():
    data = [a for group in aqew.DATA_GROUPS.values() for a in group]
    assert len(aqew.DATA) == len(data) == 247
    assert len(aqew.CALLBACKS) == 7
    assert aqew.CALLBACKS.keys().isdisjoint(data)
    assert all(a % 4 == 0 for a in (*data, *aqew.CALLBACKS))
    assert not aqew.matches(bytes(4624384))
