"""Recursive-descent disassembly of .text into code, literal pools and gaps.

Trusted seeds (the entry point and everything reached from it) are always
kept. Speculative seeds (pointers found in data, prologues inside gaps) are
explored in isolation and kept only if their whole closure decodes cleanly
without colliding with known literals or code of the other instruction set.
"""

import struct
from dataclasses import dataclass, field

from .decode import (
    COND_AL,
    K_BRANCH,
    K_CALL,
    K_INDIRECT,
    K_INVALID,
    K_RETURN,
    Decoder,
    Insn,
)

M_UNKNOWN = 0
M_ARM = 1
M_THUMB = 2
M_DATA = 3

COND_LO = 0x3
COND_LS = 0x9


class Rejected(Exception):
    def __init__(self, why: str, addr: int):
        super().__init__(why, addr)
        self.why = why
        self.addr = addr

    """A speculative closure ran into something that cannot be code."""


@dataclass
class Disassembly:
    text_start: int
    text_end: int
    marks: bytearray
    insns: dict[int, Insn] = field(
        default_factory=dict
    )  # by address (no Thumb bit)
    literals: dict[int, int] = field(default_factory=dict)  # address -> size
    functions: set[int] = field(
        default_factory=set
    )  # entry, low bit set for Thumb
    jump_tables: dict[int, list[int]] = field(
        default_factory=dict
    )  # dispatch -> targets
    pointer_tables: set[int] = field(
        default_factory=set
    )  # words holding absolute code addresses
    unresolved_indirect: set[int] = field(default_factory=set)
    adr_targets: set[int] = field(
        default_factory=set
    )  # addresses formed by ADR
    trusted_stops: list[tuple[int, str]] = field(default_factory=list)
    seeds_rejected: int = 0
    rejections: dict[int, tuple[int, str]] = field(
        default_factory=dict
    )  # seed -> (addr, why)

    def mark_at(self, addr: int) -> int:
        return self.marks[addr - self.text_start]

    def is_code(self, addr: int) -> bool:
        return self.text_start <= addr < self.text_end and self.mark_at(
            addr
        ) in (M_ARM, M_THUMB)


class _Closure:
    def __init__(self):
        self.insns: dict[int, Insn] = {}
        self.literals: dict[int, int] = {}
        self.functions: set[int] = set()
        self.jump_tables: dict[int, list[int]] = {}
        self.pointer_tables: set[int] = set()
        self.unresolved: set[int] = set()
        self.adr_targets: set[int] = set()
        self.stops: list[tuple[int, str]] = []
        self.marks: dict[int, int] = {}  # byte address -> mark, pending


class Descender:
    def __init__(self, decoder: Decoder, text_start: int, text_end: int):
        self.dec = decoder
        self.result = Disassembly(
            text_start, text_end, bytearray(text_end - text_start)
        )

    # -- marks -------------------------------------------------------------
    def _mark(self, closure: _Closure, addr: int) -> int:
        pending = closure.marks.get(addr)
        if pending is not None:
            return pending
        return self.result.mark_at(addr)

    def _claim(
        self,
        closure: _Closure,
        addr: int,
        size: int,
        mark: int,
        speculative: bool,
        why: str,
    ) -> bool:
        """Marks bytes; returns False (trusted) or raises (speculative) on conflict."""
        r = self.result
        if addr < r.text_start or addr + size > r.text_end:
            if speculative:
                raise Rejected(f"{why} outside .text", addr)
            closure.stops.append((addr, f"{why} outside .text"))
            return False
        for a in range(addr, addr + size):
            current = self._mark(closure, a)
            if current not in (M_UNKNOWN, mark):
                if speculative:
                    raise Rejected(f"{why} overlaps mark {current}", addr)
                closure.stops.append((addr, f"{why} overlaps mark {current}"))
                return False
        for a in range(addr, addr + size):
            closure.marks[a] = mark
        return True

    # -- exploration -------------------------------------------------------
    def explore(self, seeds: list[int], speculative: bool) -> bool:
        closure = _Closure()
        try:
            if speculative:
                for seed in seeds:
                    self._check_entry(seed)
            self._walk(closure, seeds, speculative)
        except Rejected as rejected:
            self.result.seeds_rejected += 1
            self.result.rejections[seeds[0]] = (rejected.addr, rejected.why)
            return False
        self._commit(closure)
        return True

    def _check_entry(self, seed: int):
        """Functions start unconditionally; Thumb ones (rare here) with PUSH {..., LR}."""
        addr = seed & ~1
        if seed & 1:
            if (
                not self.dec.contains(addr, 2)
                or (self.dec.image[addr - self.dec.base + 1]) != 0xB5
            ):
                raise Rejected("Thumb entry without PUSH {..., LR}", addr)
        elif (
            not self.dec.contains(addr)
            or (self.dec.word(addr) >> 28) != COND_AL
        ):
            raise Rejected("conditional entry", addr)

    def _walk(self, closure: _Closure, seeds: list[int], speculative: bool):
        r = self.result
        work = list(seeds)
        for seed in seeds:
            closure.functions.add(seed)
        while work:
            entry = work.pop()
            thumb = bool(entry & 1)
            addr = entry & ~1
            mark = M_THUMB if thumb else M_ARM
            after_call = False
            while True:
                if addr in closure.insns or (
                    addr in r.insns and r.insns[addr].thumb == thumb
                ):
                    break
                insn = self.dec.decode(addr, thumb)
                if insn.kind == K_INVALID:
                    if after_call:
                        break  # the callee does not return; data follows
                    if speculative:
                        raise Rejected("invalid instruction", addr)
                    closure.stops.append((addr, "invalid instruction"))
                    break
                if not self._claim(
                    closure, addr, insn.size, mark, speculative, "code"
                ):
                    break
                closure.insns[addr] = insn
                after_call = insn.kind == K_CALL and not insn.conditional
                if insn.adr is not None:
                    closure.adr_targets.add(insn.adr)
                if insn.literal is not None:
                    if self._claim(
                        closure,
                        insn.literal,
                        insn.literal_size,
                        M_DATA,
                        speculative,
                        "literal",
                    ):
                        closure.literals[insn.literal] = insn.literal_size
                if insn.kind == K_CALL:
                    closure.functions.add(insn.target)
                    work.append(insn.target)
                elif insn.kind == K_BRANCH:
                    work.append(insn.target)
                    if not insn.conditional:
                        break
                elif insn.kind == K_RETURN:
                    if not insn.conditional:
                        break
                elif insn.kind == K_INDIRECT:
                    previous = closure.insns.get(addr - 4)
                    if (
                        not thumb
                        and previous is not None
                        and previous.word == 0xE1A0E00F
                    ):
                        pass  # mov lr, pc: an indirect call that returns here
                    else:
                        targets = self._jump_table(closure, insn, speculative)
                        if targets is None:
                            closure.unresolved.add(addr)
                        else:
                            work.extend(targets)
                        if not insn.conditional:
                            break
                addr += insn.size

    def _previous_cmp_limit(
        self, closure: _Closure, addr: int, reg: int
    ) -> int | None:
        """N from the `cmp Rm, #N` that sets the flags of a table dispatch.

        Walks back up to 48 instructions of straight-line code; gives up at
        another flag setter, a write to Rm, or anything that is not plain ARM
        code.
        """
        for back in range(4, 4 * 49, 4):
            prev = closure.insns.get(addr - back) or self.result.insns.get(
                addr - back
            )
            if prev is None or prev.thumb or prev.kind != 0:
                return None
            word = prev.word
            if (word & 0x0FFFF000) == (0x03500000 | (reg << 16)):
                rot = ((word >> 8) & 0xF) * 2
                imm = word & 0xFF
                return (
                    ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF
                    if rot
                    else imm
                )
            if (word & 0x0C000000) == 0x08000000 or (
                word & 0x0C000000
            ) == 0x0C000000:
                if self._transfer_writes(word, reg):
                    return None
                continue
            if (word & 0x0E000090) == 0x00000090:
                # Multiplies, swaps, exclusives and halfword/doubleword
                # transfers share the data-processing opcode space.
                if self._extra_writes(word, reg):
                    return None
                continue
            data_processing = (word & 0x0C000000) == 0
            sets_flags = data_processing and (word >> 20) & 1
            writes_reg = (
                data_processing
                and ((word >> 12) & 0xF) == reg
                and not (0x11 <= (word >> 20) & 0x1F <= 0x17)
            )
            if sets_flags or writes_reg or (word & 0x0C000000) == 0x08000000:
                return None
            if (word & 0x0C100000) == 0x04100000 and (
                (word >> 12) & 0xF
            ) == reg:
                return None
        return None

    @staticmethod
    def _transfer_writes(word: int, reg: int) -> bool:
        """Whether a block, coprocessor or VFP instruction may set flags or
        write `reg`. Branches never get here: their kind is not plain."""
        rn, rt = (word >> 16) & 0xF, (word >> 12) & 0xF
        load, writeback = (word >> 20) & 1, (word >> 21) & 1
        if (word & 0x0E000000) == 0x08000000:  # LDM/STM, PUSH/POP
            return bool(load and (word >> reg) & 1) or bool(writeback and rn == reg)
        if (word & 0x0F000000) == 0x0E000000:  # CDP, MCR/MRC, VFP data and moves
            # MRC and VMOV/VMRS to a core register; Rt 15 sets the flags.
            return bool((word >> 4) & 1 and load) and rt in (reg, 15)
        if (word & 0x0FE00000) == 0x0C400000:  # MCRR/MRRC, VMOV of two registers
            return bool(load) and reg in (rt, rn)
        return bool(writeback) and rn == reg  # LDC/STC, VLDR/VSTR, VLDM/VSTM

    @staticmethod
    def _extra_writes(word: int, reg: int) -> bool:
        """Whether a multiply or extra load/store may set flags or write `reg`."""
        rn, rt = (word >> 16) & 0xF, (word >> 12) & 0xF
        load = (word >> 20) & 1
        if (word >> 5) & 3 == 0:  # multiply, swap or exclusive
            return bool(load) or reg in (rn, rt)
        doubleword = not load and (word >> 5) & 3 == 2  # LDRD
        if (load or doubleword) and (rt == reg or (doubleword and rt + 1 == reg)):
            return True
        writeback = not (word >> 24) & 1 or (word >> 21) & 1
        return bool(writeback) and rn == reg

    def _jump_table(
        self, closure: _Closure, insn: Insn, speculative: bool
    ) -> list[int] | None:
        if insn.thumb or insn.cond not in (COND_LO, COND_LS):
            return None
        word = insn.word
        reg = word & 0xF
        # `lo` admits indices below N, `ls` up to and including N.
        extra = 1 if insn.cond == COND_LS else 0
        # addls pc, pc, Rm, lsl #2: a table of branch instructions follows.
        if (word & 0x0FFFFFF0) == 0x008FF100:
            limit = self._previous_cmp_limit(closure, insn.addr, reg)
            if limit is None or limit > 4096:
                return None
            targets = [insn.addr + 8 + 4 * i for i in range(limit + extra)]
            closure.jump_tables[insn.addr] = targets
            return targets
        # ldrls pc, [pc, Rm, lsl #2]: a table of absolute addresses follows.
        if (word & 0x0FFFFFF0) == 0x079FF100:
            limit = self._previous_cmp_limit(closure, insn.addr, reg)
            if limit is None or limit > 4096:
                return None
            table = insn.addr + 8
            targets = []
            for i in range(limit + extra):
                slot = table + 4 * i
                if not self._claim(
                    closure, slot, 4, M_DATA, speculative, "jump table"
                ):
                    return None
                closure.literals[slot] = 4
                closure.pointer_tables.add(slot)
                targets.append(self.dec.word(slot))
            closure.jump_tables[insn.addr] = targets
            return targets
        return None

    def _commit(self, closure: _Closure):
        r = self.result
        for addr, mark in closure.marks.items():
            r.marks[addr - r.text_start] = mark
        r.insns.update(closure.insns)
        r.literals.update(closure.literals)
        r.functions |= closure.functions
        r.jump_tables.update(closure.jump_tables)
        r.pointer_tables |= closure.pointer_tables
        r.unresolved_indirect |= closure.unresolved
        r.adr_targets |= closure.adr_targets
        r.trusted_stops.extend(closure.stops)

    # -- seeds -------------------------------------------------------------
    def pointer_seeds(self, words: list[tuple[int, int]]) -> list[int]:
        """Values that may be code addresses: inside .text and not yet code or data."""
        r = self.result
        seeds = []
        for _, value in words:
            addr = value & ~1
            if not (r.text_start <= addr < r.text_end):
                continue
            if value & 1 == 0 and addr % 4:
                continue
            if r.mark_at(addr) != M_UNKNOWN:
                continue
            seeds.append(value)
        return sorted(set(seeds))

    def prologue_seeds(self) -> list[int]:
        """`push {..., lr}` words at the start of unknown runs."""
        r = self.result
        seeds = []
        previous_known = True
        for addr in range(r.text_start, r.text_end, 4):
            unknown = r.mark_at(addr) == M_UNKNOWN
            if unknown:
                word = self.dec.word(addr)
                if (word & 0xFFFF4000) == 0xE92D4000:
                    seeds.append(addr)
                elif previous_known and (word >> 28) == COND_AL:
                    seeds.append(addr)
            previous_known = not unknown
        return seeds


def data_words(
    image: bytes, base: int, start: int, end: int
) -> list[tuple[int, int]]:
    """(address, value) for every aligned word in [start, end)."""
    begin = start - base
    count = (end - start) // 4
    values = struct.unpack_from(f"<{count}I", image, begin)
    return [(start + 4 * i, v) for i, v in enumerate(values)]


def disassemble(
    decoder: Decoder,
    text_start: int,
    text_end: int,
    entry: int,
    data_ranges: list[tuple[int, int]],
) -> Disassembly:
    d = Descender(decoder, text_start, text_end)
    d.explore([entry], speculative=False)
    static_words = []
    for start, end in data_ranges:
        static_words.extend(data_words(decoder.image, decoder.base, start, end))
    while True:
        literal_words = [
            (a, decoder.word(a))
            for a, size in d.result.literals.items()
            if size == 4
        ]
        seeds = d.pointer_seeds(static_words + literal_words)
        progress = False
        for seed in seeds:
            if d.result.mark_at(seed & ~1) == M_UNKNOWN and d.explore(
                [seed], speculative=True
            ):
                progress = True
        if not progress:
            for seed in d.prologue_seeds():
                if d.result.mark_at(seed) == M_UNKNOWN and d.explore(
                    [seed], speculative=True
                ):
                    progress = True
        if not progress:
            return d.result
