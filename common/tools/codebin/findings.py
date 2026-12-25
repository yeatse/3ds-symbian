"""Patch and relocation discovery on top of the recovered disassembly."""

import bisect
from collections import Counter
from dataclasses import dataclass, field

from patch_format import (
    ORIG_IMAGE_BASE,
    REGION_BASES,
    REGION_SIZES,
    PatchEntry,
    PatchType,
    Region,
    RelocEntry,
    RelocType,
)

from . import reviewed
from .decode import (
    K_PLAIN,
    K_BRANCH,
    K_CALL,
    K_CALL_INDIRECT,
    K_INDIRECT,
    K_RETURN,
    K_SVC,
    Insn,
    _rotated_imm,
)
from .noreturn import entries_after_noreturn_calls, noreturn_functions
from .descent import M_ARM, M_DATA, M_THUMB, M_UNKNOWN, Disassembly

SHARED_CONFIG = 0x1FF80000
SHARED_PAGE = 0x1FF81000
SHARED_END = 0x1FF82000
APP_HEAP_BASE = 0x08000000
HEAP_CALL_WINDOW = 0x40
# SDK address-region allocators are set up as `mov r1, #base; mov r2, #size`
# around a call to the region init function.
VRAM_BASE = REGION_BASES[Region.VRAM]
VRAM_SIZE = REGION_SIZES[Region.VRAM]
# Regions whose pointers SDK code classifies with immediate range checks.
CHECKED_REGIONS = (Region.LINEAR, Region.VRAM, Region.AUX)
RANGE_PAIR_WINDOW = 4  # instructions from `cmp x, #base` to `cmp y, #end`
SVC_CONTROL_MEMORY = 0x01
WRAPPER_MAX_INSNS = 16
UNDECODED = "points into undecoded .text"
TEXT_DATA = "points into data inside .text"


@dataclass
class Site:
    insn: Insn
    lr_live: bool
    patch: PatchEntry | None = None
    wrapper_entry: int | None = None
    problem: str | None = None


@dataclass
class Pointer:
    addr: int
    value: int
    region: str  # literal / text-unknown / rodata / data
    confidence: str  # high / low
    reason: str = ""


@dataclass
class Findings:
    svc_sites: list[Site] = field(default_factory=list)
    mrc_sites: list[Site] = field(default_factory=list)
    patches: list[PatchEntry] = field(default_factory=list)
    pointers: list[Pointer] = field(default_factory=list)
    shared: list[RelocEntry] = field(default_factory=list)
    heap_literals: list[tuple[int, bool]] = field(
        default_factory=list
    )  # (addr, emitted)
    vram_literals: list[RelocEntry] = field(default_factory=list)
    region_checks: list[tuple[int, int, Region, bool]] = field(
        default_factory=list
    )  # (addr, immediate, region, patched): range checks on fixed regions
    region_immediates: list[tuple[int, int, Region | None]] = field(
        default_factory=list
    )  # (addr, value, region patched or None): MOV Rd, #region base
    synthesized: list[Insn] = field(
        default_factory=list
    )  # MOV Rd, #image-address
    relocations: list[RelocEntry] = field(default_factory=list)
    raw_counts: Counter = field(default_factory=Counter)
    noreturn: set[int] = field(default_factory=set)
    undecoded_sites: list[tuple[int, str]] = field(
        default_factory=list
    )  # (addr, kind)


def _straight_line_entry(dis: Disassembly, addr: int) -> int | None:
    """Function entry from which `addr` is reached by straight-line code."""
    a = addr
    for _ in range(WRAPPER_MAX_INSNS):
        if a in dis.functions:
            return a
        previous = dis.insns.get(a - 4)
        if (
            previous is None
            or previous.kind in (K_RETURN, K_BRANCH, K_INDIRECT)
            and not previous.conditional
        ):
            return None
        a -= 4
    return None


def _leaf_wrapper(dis: Disassembly, site: Insn) -> int | None:
    """Entry of a leaf SVC wrapper: one SVC, no calls or branches, ends in a return."""
    entry = _straight_line_entry(dis, site.addr)
    if entry is None:
        return None
    a = entry
    svcs = 0
    for _ in range(WRAPPER_MAX_INSNS):
        insn = dis.insns.get(a)
        if insn is None or insn.kind in (
            K_CALL,
            K_CALL_INDIRECT,
            K_INDIRECT,
            K_BRANCH,
        ):
            return None
        if insn.kind == K_SVC:
            svcs += 1
        if insn.kind == K_RETURN:
            return entry if svcs == 1 and not insn.conditional else None
        a += insn.size
    return None


def _wrapper_body(dis: Disassembly, entry: int) -> tuple[int, ...]:
    words = []
    a = entry
    while True:
        insn = dis.insns[a]
        words.append(insn.word)
        if insn.kind == K_RETURN:
            return tuple(words)
        a += insn.size


def _bare_tail(dis: Disassembly, site: Insn) -> bool:
    """`svc #N; bx lr`: the SVC itself can serve as the wrapper entry."""
    following = dis.insns.get(site.addr + 4)
    return (
        not site.conditional
        and following is not None
        and following.kind == K_RETURN
        and following.reads_lr
        and not following.conditional
    )


def _offset(addr: int) -> int:
    return addr - ORIG_IMAGE_BASE


def find_patches(
    dis: Disassembly, live: dict[int, bool], f: Findings, late_rules: bool = True
):
    entered = {a & ~1 for a in dis.functions} | {
        i.target & ~1
        for i in dis.insns.values()
        if i.kind in (K_BRANCH, K_CALL) and i.target is not None
    }
    for insn in sorted(dis.insns.values(), key=lambda i: i.addr):
        if insn.kind == K_SVC:
            site = Site(insn, live[insn.addr])
            if insn.thumb:
                site.problem = (
                    "Thumb SVC cannot take an equal-length ARM branch"
                )
            elif not site.lr_live:
                site.patch = PatchEntry(
                    _offset(insn.addr),
                    PatchType.SVC_INLINE_BL,
                    insn.svc,
                    insn.cond,
                )
            else:
                # At `svc; bx lr` the SVC word serves every way in, including
                # tail calls that skip the wrapper's argument setup.
                bare = insn.addr if _bare_tail(dis, insn) else None
                wrapper = _leaf_wrapper(dis, insn)
                if late_rules:
                    entry = wrapper if bare is None else bare
                else:
                    entry = bare if wrapper is None else wrapper
                if late_rules and entry is not None and any(
                    a in entered for a in range(entry + 4, insn.addr + 4, 4)
                ):
                    site.problem = "wrapper has a second entry before its SVC"
                elif entry is not None and not insn.conditional:
                    site.wrapper_entry = entry
                    site.patch = PatchEntry(
                        _offset(entry), PatchType.SVC_WRAPPER_B, insn.svc
                    )
                else:
                    site.problem = "LR live and not a leaf wrapper"
            f.svc_sites.append(site)
        elif insn.mrc_tls_rd is not None:
            site = Site(insn, live[insn.addr])
            rd = insn.mrc_tls_rd
            following = dis.insns.get(insn.addr + 4)
            tail = (
                insn.addr in dis.functions
                and not insn.conditional
                and following is not None
                and following.kind == K_RETURN
                and not following.conditional
            )
            if rd > 12:
                site.problem = f"MRC into r{rd}"
            elif tail:
                site.patch = PatchEntry(
                    _offset(insn.addr), PatchType.TLS_TAIL_B, rd
                )
            elif not site.lr_live:
                site.patch = PatchEntry(
                    _offset(insn.addr), PatchType.TLS_INLINE_BL, rd, insn.cond
                )
            else:
                site.patch = PatchEntry(
                    _offset(insn.addr), PatchType.TLS_SITE_B, rd, insn.cond
                )
            f.mrc_sites.append(site)
    bodies: dict[int, set[tuple[int, ...]]] = {}
    for site in f.svc_sites:
        if site.wrapper_entry is not None:
            bodies.setdefault(site.insn.svc, set()).add(
                _wrapper_body(dis, site.wrapper_entry)
            )
    for site in f.svc_sites:
        if site.wrapper_entry is not None and len(bodies[site.insn.svc]) > 1:
            site.problem = f"wrappers for svc {site.insn.svc:#x} differ; one trampoline cannot serve them"
            site.patch = None
    seen = {}
    for site in f.svc_sites + f.mrc_sites:
        if site.patch is None:
            continue
        previous = seen.get(site.patch.img_offset)
        if previous is not None and previous != site.patch:
            site.problem = "conflicting patch at the same offset"
            site.patch = None
            continue
        seen[site.patch.img_offset] = site.patch
    f.patches = sorted(seen.values())


def find_undecoded_sites(dis: Disassembly, image: bytes, f: Findings):
    """SVC/MRC encodings in .text bytes the descent did not reach.

    Not every hit is code, but each one is a site no patch covers if it is.
    """
    for addr in range(dis.text_start, dis.text_end - 3, 4):
        if dis.mark_at(addr) != M_UNKNOWN:
            continue
        word = int.from_bytes(
            image[addr - ORIG_IMAGE_BASE : addr - ORIG_IMAGE_BASE + 4], "little"
        )
        if word >> 28 == 0xF:
            continue
        if (word & 0x0F000000) == 0x0F000000 and (word & 0xFFFFFF) < 0x80:
            f.undecoded_sites.append((addr, f"svc {word & 0xFFFFFF:#x}"))
        elif (word & 0x0FFF0FFF) == 0x0E1D0F70:
            f.undecoded_sites.append((addr, f"mrc tls r{(word >> 12) & 0xF}"))


def _halfword_pair(value: int) -> bool:
    """Both halfwords below 0x100: UTF-16 ASCII text or a small u16 pair."""
    return value != 0 and (value & 0xFF00FF00) == 0


MID_FUNCTION = "code address inside a function (likely a constant)"


def _code_targets(dis: Disassembly, f: "Findings") -> set[int]:
    """Code addresses a real pointer may hold: entries and dispatch targets."""
    f.noreturn = noreturn_functions(dis)
    targets = {a & ~1 for a in dis.functions} | dis.adr_targets
    targets |= entries_after_noreturn_calls(dis, f.noreturn)
    targets |= {s.wrapper_entry for s in f.svc_sites if s.wrapper_entry}
    # `mov r0, r0` pads between functions.
    targets |= {
        insn.addr + 4
        for insn in dis.insns.values()
        if insn.word == 0xE1A00000 and insn.addr + 4 in dis.insns
    }
    for entries in dis.jump_tables.values():
        targets.update(t & ~1 for t in entries)
    return targets


def _classify_target(
    dis: Disassembly, value: int, code_targets: set[int]
) -> tuple[str, str]:
    """Confidence that an in-image value is a real pointer, with the reason if low."""
    if not (dis.text_start <= value & ~1 < dis.text_end):
        return "high", ""
    addr = value & ~1
    mark = dis.mark_at(addr)
    if value & 1:
        return (
            ("high", "")
            if mark == M_THUMB
            else ("low", "odd value into non-Thumb .text")
        )
    if mark == M_ARM:
        insn = dis.insns.get(addr)
        if insn is None:
            return "low", "inside an ARM instruction"
        # PUSH {..., LR}: an entry the descent only reached by falling in.
        if addr in code_targets or (insn.word & 0xFFFF4000) == 0xE92D4000:
            return "high", ""
        return "low", MID_FUNCTION
    if mark == M_DATA:
        # Code takes no addresses of literal pool words; these are constants
        # such as IPC headers. A missed pointer still traps as MISSED_RELOC.
        if addr in dis.pointer_tables:
            return "high", ""
        return "low", TEXT_DATA
    if mark == M_UNKNOWN:
        return "low", UNDECODED
    return "low", "points into Thumb code without the Thumb bit"


def binary_blobs(image: bytes) -> list[tuple[int, int, str]]:
    """Address ranges of embedded containers that hold no CPU pointers."""
    blobs = []

    def u32(offset: int) -> int:
        return int.from_bytes(image[offset : offset + 4], "little")

    at = image.find(b"DSP1")
    while at >= 0x100:
        # The magic follows a 0x100-byte signature; the total size is next.
        blobs.append((at - 0x100, at - 0x100 + u32(at + 4), "DSP component"))
        at = image.find(b"DSP1", at + 4)
    at = image.find(b"DVLB")
    while at >= 0:
        end = at
        for i in range(u32(at + 4)):
            dvle = at + u32(at + 8 + 4 * i)
            if image[dvle : dvle + 4] != b"DVLE":
                raise ValueError(f"malformed DVLB at {at:#x}")
            # The symbol table is the last part of a DVLE.
            end = max(end, dvle + u32(dvle + 0x38) + u32(dvle + 0x3C))
        blobs.append((at, end, "shader binary"))
        at = image.find(b"DVLB", at + 4)
    return [
        (ORIG_IMAGE_BASE + start, ORIG_IMAGE_BASE + end, name)
        for start, end, name in blobs
    ]


def _in_string(image: bytes, value: int) -> bool:
    """Whether `value` addresses NUL-terminated text: ASCII or a multibyte
    encoding, but no control bytes other than line breaks and tabs."""
    start = value - ORIG_IMAGE_BASE
    end = image.find(b"\0", start)
    return end >= 0 and all(
        b >= 0x20 or b in b"\t\n\r" for b in image[start:end]
    )


INLINE_STRING = "inside a string the code addresses with ADR"


def _inline_string_words(dis: Disassembly, image: bytes) -> set[int]:
    """Words of the strings kept between functions, addressed with ADR.

    The last word of such a string ends in NUL and can look like a pointer:
    "...DB:" ends in 0x003A4244. A string that fits in one word cannot be
    told from a table of pointers and is not included.
    """
    words = set()
    for start in dis.adr_targets:
        if not dis.text_start <= start < dis.text_end or start % 4:
            continue
        offset = start - ORIG_IMAGE_BASE
        end = image.find(b"\0", offset)
        if end - offset >= 4 and _in_string(image, start):
            words.update(range(start, ORIG_IMAGE_BASE + end + 1, 4))
    return words


LOCAL_TABLE_WINDOW = 0x100


def _no_fall_through(dis: Disassembly, addr: int) -> bool:
    """Whether `addr` is only reachable by a jump: it follows data or an
    unconditional transfer, as a function the descent merged into its
    neighbour does."""
    previous = dis.insns.get(addr - 4)
    return previous is None or (
        previous.kind in (K_RETURN, K_BRANCH, K_INDIRECT)
        and not previous.conditional
    )


PC_OFFSET_WINDOW = 16
PC_RELATIVE = "offset added to PC, not a pointer"


def _pc_relative_literals(dis: Disassembly) -> set[int]:
    """Literals loaded into Rd and then combined with PC (`add Rd, pc, Rd`).

    Position-independent code keeps PC-relative offsets in literal pools;
    their values can fall inside the image by chance.
    """
    found = set()
    for insn in dis.insns.values():
        if insn.thumb or insn.literal is None or insn.literal_size != 4:
            continue
        if (insn.word & 0x0C500000) != 0x04100000:  # LDR (word), not LDRB
            continue
        rd = (insn.word >> 12) & 0xF
        addr = insn.addr + 4
        for _ in range(PC_OFFSET_WINDOW):
            nxt = dis.insns.get(addr)
            if nxt is None or nxt.thumb:
                break
            w = nxt.word
            rn, rm, dest = (w >> 16) & 0xF, w & 0xF, (w >> 12) & 0xF
            data_register = (w & 0x0E000010) == 0  # data processing, Rm form
            load_register = (w & 0x0E000010) == 0x06000000
            if (data_register or load_register) and {rn, rm} == {15, rd}:
                found.add(insn.literal)
                break
            if nxt.kind not in (K_PLAIN, K_SVC) or (
                (w & 0x0C000000) in (0, 0x04000000) and dest == rd
            ):
                break
            addr += 4
    return found


IPC_HEADER = "IPC header stored to the TLS command buffer"
IPC_WINDOW = 8


def _ipc_header_literals(dis: Disassembly) -> set[int]:
    """Literals stored as word 0 of the IPC command buffer (TLS + 0x80).

    Headers `0x00CCxxyy` fall inside the image for some command ids.
    """
    found = set()
    for insn in dis.insns.values():
        if insn.thumb or insn.literal is None or insn.literal_size != 4:
            continue
        if (insn.word & 0x0C500000) != 0x04100000:
            continue
        rd = (insn.word >> 12) & 0xF
        addr = insn.addr + 4
        for _ in range(IPC_WINDOW):
            nxt = dis.insns.get(addr)
            if nxt is None or nxt.thumb:
                break
            w = nxt.word
            # STR Rd, [Rn, #0x80] or [Rn, #0x80]!, immediate, pre-indexed, up.
            if (w & 0x0FD00FFF) == 0x05800080 and (w >> 12) & 0xF == rd:
                if _tls_base(dis, nxt.addr, (w >> 16) & 0xF):
                    found.add(insn.literal)
                break
            if nxt.kind not in (K_PLAIN, K_SVC) or (
                (w & 0x0C000000) in (0, 0x04000000) and (w >> 12) & 0xF == rd
            ):
                break
            addr += 4
    return found


def _tls_base(dis: Disassembly, addr: int, rn: int) -> bool:
    """Whether Rn was last written by `mrc p15, 0, Rn, c13, c0, 3` shortly before addr."""
    for back in range(1, 2 * IPC_WINDOW + 1):
        prev = dis.insns.get(addr - 4 * back)
        if prev is None or prev.thumb:
            return False
        if prev.mrc_tls_rd is not None:
            if prev.mrc_tls_rd == rn:
                return True
            continue
        w = prev.word
        if prev.kind not in (K_PLAIN, K_SVC):
            return False
        is_store = (w & 0x0C100000) == 0x04000000
        if (w & 0x0C000000) in (0, 0x04000000) and not is_store and (w >> 12) & 0xF == rn:
            return False
    return False


def find_relocations(
    dis: Disassembly, layout: dict, image: bytes, image_end: int, f: Findings
):
    def word(addr: int) -> int:
        return int.from_bytes(
            image[addr - ORIG_IMAGE_BASE : addr - ORIG_IMAGE_BASE + 4], "little"
        )

    candidates: list[tuple[int, str]] = []
    for addr, size in sorted(dis.literals.items()):
        if size == 4:
            candidates.append((addr, "literal"))
        elif size == 8:
            candidates += [(addr, "literal"), (addr + 4, "literal")]
    for addr in range(dis.text_start, dis.text_end - 3, 4):
        if all(dis.mark_at(addr + i) == M_UNKNOWN for i in range(4)):
            candidates.append((addr, "text-unknown"))
    for name in ("rodata", "data"):
        start = layout[name]["address"]
        for addr in range(start, start + layout[name]["size"] - 3, 4):
            candidates.append((addr, name))

    literal_set = {a for a, region in candidates if region == "literal"}
    heap_functions = set()
    for site in f.svc_sites:
        if site.insn.svc == SVC_CONTROL_MEMORY:
            entry = site.wrapper_entry or _straight_line_entry(
                dis, site.insn.addr
            )
            if entry is not None:
                heap_functions.add(entry)
    heap_callers = {
        i.addr
        for i in dis.insns.values()
        if i.kind == K_CALL and i.target in heap_functions
    }

    pc_offsets = _pc_relative_literals(dis)
    ipc_headers = _ipc_header_literals(dis)
    code_targets = _code_targets(dis, f)
    audited = reviewed.for_image(image)
    relocs: dict[int, RelocEntry] = {}

    blobs = binary_blobs(image)
    inline_strings = _inline_string_words(dis, image)

    def in_table(addr: int) -> bool:
        """Both neighbours are null or image pointers, as in a vtable."""
        return all(
            w == 0 or (ORIG_IMAGE_BASE <= w < image_end and w % 4 == 0)
            for w in (word(addr - 4), word(addr + 4))
        )

    for addr, region in candidates:
        value = word(addr)
        if ORIG_IMAGE_BASE <= value < image_end:
            confidence, reason = _classify_target(dis, value, code_targets)
            if addr in audited.callbacks:
                confidence, reason = "high", reviewed.CALLBACK_REASON
            elif addr in audited.data:
                confidence, reason = "low", reviewed.DATA_REASON + audited.data[addr]
            elif addr in pc_offsets:
                confidence, reason = "low", PC_RELATIVE
            elif addr in ipc_headers:
                confidence, reason = "low", IPC_HEADER
            elif (
                confidence == "high"
                and region in ("rodata", "data")
                and _halfword_pair(value)
                and (
                    _halfword_pair(word(addr - 4))
                    or _halfword_pair(word(addr + 4))
                )
            ):
                confidence, reason = (
                    "low",
                    "inside a run of 16-bit pairs (text or table)",
                )
            static = region in ("rodata", "data")
            blob = next((n for a, b, n in blobs if a <= addr < b), None)
            if addr in audited.callbacks or addr in audited.data:
                pass
            elif blob:
                confidence, reason = "low", f"inside a {blob}"
            elif region == "text-unknown" and addr in inline_strings:
                confidence, reason = "low", INLINE_STRING
            elif (
                static
                and dis.text_start <= value < dis.text_end
                and value % 4 == 0
                and (reason == MID_FUNCTION or "16-bit" in reason)
                and _no_fall_through(dis, value)
                and in_table(addr)
            ):
                confidence, reason = "high", "table entry past a function's end"
            elif (
                audited.late_rules
                and static
                and value % 4
                and value >= dis.text_end
                and not _in_string(image, value)
            ):
                confidence, reason = "low", "unaligned value, not a string"
            elif reason == UNDECODED and static and not in_table(addr):
                reason = "undecoded .text value outside a pointer table"
            elif (
                reason == UNDECODED
                and region == "text-unknown"
                and 0 < addr - value <= LOCAL_TABLE_WINDOW
                and _no_fall_through(dis, value)
            ):
                confidence, reason = "high", "literal for the block before it"
            f.pointers.append(Pointer(addr, value, region, confidence, reason))
            f.raw_counts[f"{region}:{confidence}"] += 1
            if confidence == "high" or (
                reason == UNDECODED and region != "text-unknown"
            ):
                relocs[addr] = RelocEntry(_offset(addr), RelocType.IMG_DELTA)
        elif SHARED_CONFIG <= value < SHARED_END and addr in literal_set:
            kind = (
                RelocType.SHARED_CONFIG
                if value < SHARED_PAGE
                else RelocType.SHARED_PAGE
            )
            base = SHARED_CONFIG if value < SHARED_PAGE else SHARED_PAGE
            entry = RelocEntry(_offset(addr), kind, value - base)
            relocs[addr] = entry
            f.shared.append(entry)
        elif value == APP_HEAP_BASE and addr in literal_set:
            users = [i for i in dis.insns.values() if i.literal == addr]
            emitted = any(
                any(c for c in heap_callers if 0 <= c - u.addr < 0x100)
                for u in users
            )
            f.heap_literals.append((addr, emitted))
            if emitted:
                relocs[addr] = RelocEntry(
                    _offset(addr), RelocType.REGION_BASE, 0, Region.APP_HEAP
                )
        elif (
            VRAM_BASE <= value < VRAM_BASE + VRAM_SIZE
            and addr in literal_set
            and (value & 0xFFFF) in (0, 0xFFFF)
        ):
            entry = RelocEntry(
                _offset(addr), RelocType.REGION_BASE, value - VRAM_BASE, Region.VRAM
            )
            relocs[addr] = entry
            f.vram_literals.append(entry)

    for slot, target in audited.callbacks.items():
        if word(slot) != target or slot not in relocs:
            raise ValueError(f"missing reviewed callback at {slot:#x}")
    for slot in audited.data:
        if slot in relocs:
            raise ValueError(f"relocation on reviewed data at {slot:#x}")

    for insn in dis.insns.values():
        if insn.thumb or (insn.word & 0x0FEF0000) != 0x03A00000:  # MOV Rd, #imm
            continue
        rot = ((insn.word >> 8) & 0xF) * 2
        imm = insn.word & 0xFF
        value = (
            ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
        )
        if ORIG_IMAGE_BASE <= value < image_end:
            f.synthesized.append(insn)
    f.relocations = sorted(relocs.values())
    _find_region_immediates(dis, heap_functions, heap_callers, f)
    _find_region_checks(dis, f)


def _find_region_immediates(
    dis: Disassembly, heap_functions: set, heap_callers: set, f: Findings
):
    """MOV Rd, #base of a fixed 3DS region, where the SDK takes it as the
    region's start, becomes PATCH_REGION_BASE_SITE:
    - the application heap: next to a call that grows the heap;
    - an address-region allocator: next to `mov Rx, #size` and a call."""
    entries = sorted(dis.functions)

    def owner(addr: int) -> int | None:
        index = bisect.bisect_right(entries, addr) - 1
        return entries[index] if index >= 0 else None

    related = set(heap_functions) | {owner(c) for c in heap_callers}
    heap_calls = [
        i.addr
        for i in dis.insns.values()
        if i.kind == K_CALL and i.target in related
    ]

    def mov_imm(insn: Insn | None) -> int | None:
        if insn is None or insn.thumb or insn.conditional:
            return None
        if (insn.word & 0x0FFF0000) != 0x03A00000:  # MOV, no S
            return None
        return _rotated_imm(insn.word)

    def heap_site(insn: Insn) -> bool:
        return any(
            0 < abs(c - insn.addr) <= HEAP_CALL_WINDOW
            and owner(c) == owner(insn.addr)
            for c in heap_calls
        )

    def allocator_site(insn: Insn, region: Region) -> bool:
        near = [dis.insns.get(insn.addr + d) for d in (-8, -4, 4, 8)]
        sized = any(mov_imm(n) == REGION_SIZES[region] for n in near)
        call = any(
            n is not None and n.kind in (K_CALL, K_BRANCH) and not n.conditional
            for n in (dis.insns.get(insn.addr + 4), dis.insns.get(insn.addr + 8))
        )
        return sized and call

    by_base = {base: region for region, base in REGION_BASES.items()}
    for insn in sorted(dis.insns.values(), key=lambda i: i.addr):
        if insn.thumb or (insn.word & 0x0FFF0000) != 0x03A00000:  # MOV, no S
            continue
        value = _rotated_imm(insn.word)
        region = by_base.get(value)
        if region is None:
            continue
        rd = (insn.word >> 12) & 0xF
        if region == Region.APP_HEAP:
            hit = heap_site(insn)
        elif region == Region.VRAM:
            hit = True  # no constant shares this value
        else:
            hit = not insn.conditional and allocator_site(insn, region)
        hit = hit and rd <= 12
        f.region_immediates.append((insn.addr, value, region if hit else None))
        if hit:
            f.patches.append(
                PatchEntry(
                    _offset(insn.addr),
                    PatchType.REGION_BASE_SITE,
                    rd,
                    insn.cond,
                    region,
                )
            )
    f.patches.sort()


_DP_ADD, _DP_SUB, _DP_CMP, _DP_CMN = 4, 2, 10, 11


def _region_constant(value: int) -> tuple[Region, int] | None:
    """(region, sign) when value is +-(base + k), 0 <= k <= size."""
    for region in CHECKED_REGIONS:
        base, size = REGION_BASES[region], REGION_SIZES[region]
        if (value - base) & 0xFFFFFFFF <= size:
            return region, 1
        if (-value - base) & 0xFFFFFFFF <= size:
            return region, -1
    return None


def _find_region_checks(dis: Disassembly, f: Findings):
    """Pointer classification by fixed 3DS ranges becomes REGION_IMM_SITE:
    - offset form: `add/sub Rd, Rn, #-base` then `cmp Rd, #size`;
    - bounds: `cmp x, #base` then, within a few insns, `cmp y, #base + size`.
    Other uses of these constants are reported, not patched."""

    def dp_imm(addr: int):
        insn = dis.insns.get(addr)
        if insn is None or insn.thumb or (insn.word & 0x0E000000) != 0x02000000:
            return None
        return insn, (insn.word >> 21) & 0xF, _rotated_imm(insn.word)

    found: dict[int, tuple[Insn, int, Region, bool]] = {}
    for insn in sorted(dis.insns.values(), key=lambda i: i.addr):
        decoded = dp_imm(insn.addr)
        if decoded is None:
            continue
        _, op, value = decoded
        if op not in (_DP_ADD, _DP_SUB, _DP_CMP, _DP_CMN):
            continue
        match = _region_constant(value)
        if match is None:
            continue
        region, sign = match
        base, size = REGION_BASES[region], REGION_SIZES[region]
        w = insn.word
        rd, rn = (w >> 12) & 0xF, (w >> 16) & 0xF
        hit = found.get(insn.addr, (None, None, None, False))[3]
        if op in (_DP_ADD, _DP_SUB) and rn != 15 and rd != 15:
            offset = value if op == _DP_SUB else -value & 0xFFFFFFFF
            if offset == base:
                for step in (4, 8):
                    nxt = dp_imm(insn.addr + step)
                    if nxt and nxt[1] == _DP_CMP and nxt[2] == size and (
                        (nxt[0].word >> 16) & 0xF
                    ) == rd:
                        hit = True
                        break
        elif op == _DP_CMP and value == base and rn != 15:
            for step in range(1, RANGE_PAIR_WINDOW + 1):
                nxt = dp_imm(insn.addr + 4 * step)
                if nxt and nxt[1] == _DP_CMP and nxt[2] == base + size:
                    hit = True
                    upper = nxt[0]
                    found[upper.addr] = (upper, nxt[2], region, True)
                    break
        if insn.addr not in found or hit:
            found[insn.addr] = (insn, value, region, hit)

    for addr in sorted(found):
        insn, value, region, hit = found[addr]
        f.region_checks.append((addr, value, region, hit))
        if not hit:
            continue
        w = insn.word
        used = {(w >> 12) & 0xF, (w >> 16) & 0xF}
        scratch = next(r for r in range(13) if r not in used)
        f.patches.append(
            PatchEntry(
                _offset(addr), PatchType.REGION_IMM_SITE, scratch, insn.cond, region
            )
        )
    f.patches.sort()
