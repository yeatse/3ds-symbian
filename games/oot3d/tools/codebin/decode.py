"""Instruction decoding for the 3DS ARM11 (ARMv6K) code image.

Capstone decides validity and register usage; the encodings the analysis
depends on (branches, PC-relative loads, SVC, MRC) are decoded from the raw
bits so their semantics never hinge on disassembler operand conventions.
"""

import struct
from dataclasses import dataclass

from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
from capstone.arm import ARM_REG_LR, ARM_REG_PC, ARM_REG_SP

COND_AL = 0xE
LR = 14
PC = 15

# Instruction kinds that matter for control flow.
K_PLAIN = 0
K_BRANCH = 1  # B imm (maybe conditional)
K_CALL = 2  # BL imm, or BLX imm (switches to Thumb)
K_RETURN = 3  # BX LR, MOV PC, LR, POP {..., PC}, LDM ... PC
K_INDIRECT = 4  # any other PC write: BX Rm, MOV PC, Rm, LDR PC, ...
K_CALL_INDIRECT = 5  # BLX Rm
K_SVC = 6
K_INVALID = 7


@dataclass(slots=True)
class Insn:
    addr: int
    size: int
    thumb: bool
    word: int
    kind: int
    cond: int
    target: int | None = None  # branch/call target, low bit set for Thumb
    literal: int | None = None  # address read by a PC-relative load
    literal_size: int = 0
    adr: int | None = None  # address formed by ADD/SUB Rd, PC, #imm
    reads_lr: bool = False
    writes_lr: bool = False
    svc: int | None = None
    mrc_tls_rd: int | None = None  # Rd of MRC p15,0,Rd,c13,c0,3
    text: str = ""

    @property
    def conditional(self) -> bool:
        return self.cond != COND_AL


def _rotated_imm(word: int) -> int:
    rot = ((word >> 8) & 0xF) * 2
    imm = word & 0xFF
    return ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm


def _arm_pc_relative(word: int, pc: int) -> tuple[int | None, int, int | None]:
    """Returns (literal address, literal size, adr address) for one ARM word."""
    base = (pc + 8) & ~3
    up = (word >> 23) & 1
    indexed = (word >> 24) & 1 and not (word >> 21) & 1
    # LDR / LDRB (literal): cond 010 P U B W 1 1111 Rt imm12
    if (word & 0x0E1F0000) == 0x041F0000 and indexed:
        offset = word & 0xFFF
        size = 1 if (word >> 22) & 1 else 4
        return base + offset if up else base - offset, size, None
    # LDRH / LDRSB / LDRSH / LDRD (literal): cond 000 P U 1 W L 1111 Rt imm4 1 op 1 imm4
    if (word & 0x0E4F0090) == 0x004F0090 and indexed:
        offset = ((word >> 4) & 0xF0) | (word & 0xF)
        op = (word >> 5) & 3
        size = ({1: 2, 2: 1, 3: 2} if (word >> 20) & 1 else {2: 8}).get(op, 0)
        if size:
            return base + offset if up else base - offset, size, None
    # VLDR (literal)
    if (word & 0x0F3F0E00) == 0x0D1F0A00:
        offset = (word & 0xFF) * 4
        size = 8 if (word >> 8) & 1 else 4
        return base + offset if up else base - offset, size, None
    # ADR: ADD/SUB Rd, PC, #imm
    if (word & 0x0FFF0000) == 0x028F0000:
        return None, 0, (pc + 8 + _rotated_imm(word)) & 0xFFFFFFFF
    if (word & 0x0FFF0000) == 0x024F0000:
        return None, 0, (pc + 8 - _rotated_imm(word)) & 0xFFFFFFFF
    return None, 0, None


class Decoder:
    """Decodes and caches instructions of one image."""

    def __init__(self, image: bytes, base: int):
        self.image = image
        self.base = base
        self.end = base + len(image)
        self._arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        self._arm.detail = True
        self._thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        self._thumb.detail = True
        self._cache: dict[tuple[int, bool], Insn] = {}

    def word(self, addr: int) -> int:
        return struct.unpack_from("<I", self.image, addr - self.base)[0]

    def contains(self, addr: int, size: int = 4) -> bool:
        return self.base <= addr and addr + size <= self.end

    def decode(self, addr: int, thumb: bool = False) -> Insn:
        key = (addr, thumb)
        insn = self._cache.get(key)
        if insn is None:
            insn = self._decode_thumb(addr) if thumb else self._decode_arm(addr)
            self._cache[key] = insn
        return insn

    def _invalid(self, addr: int, thumb: bool, word: int) -> Insn:
        return Insn(addr, 2 if thumb else 4, thumb, word, K_INVALID, COND_AL)

    def _decode_arm(self, addr: int) -> Insn:
        if addr % 4 or not self.contains(addr):
            return self._invalid(addr, False, 0)
        word = self.word(addr)
        cond = word >> 28
        if cond == 0xF:
            # Unconditional space: only BLX imm, CLREX and barriers are expected in user code.
            if (word & 0xFE000000) == 0xFA000000:
                offset = ((word & 0xFFFFFF) << 2) | (((word >> 24) & 1) << 1)
                if offset & 0x2000000:
                    offset -= 0x4000000
                target = (addr + 8 + offset) | 1
                return Insn(
                    addr,
                    4,
                    False,
                    word,
                    K_CALL,
                    COND_AL,
                    target=target,
                    writes_lr=True,
                    text=f"blx #{target & ~1:#x}",
                )
        cs = next(
            self._arm.disasm(
                self.image[addr - self.base : addr - self.base + 4], addr, 1
            ),
            None,
        )
        if cs is None:
            return self._invalid(addr, False, word)
        reads, writes = cs.regs_access()
        insn = Insn(
            addr,
            4,
            False,
            word,
            K_PLAIN,
            cond if cond != 0xF else COND_AL,
            reads_lr=ARM_REG_LR in reads,
            writes_lr=ARM_REG_LR in writes,
            text=f"{cs.mnemonic} {cs.op_str}".strip(),
        )
        insn.literal, insn.literal_size, insn.adr = _arm_pc_relative(word, addr)
        if (word & 0x0E000000) == 0x0A000000 and cond != 0xF:
            offset = (word & 0xFFFFFF) << 2
            if offset & 0x2000000:
                offset -= 0x4000000
            insn.target = addr + 8 + offset
            if (word >> 24) & 1:
                insn.kind = K_CALL
                insn.writes_lr = True
            else:
                insn.kind = K_BRANCH
        elif (
            word & 0x0FFFFFF0
        ) == 0x012FFF10:  # BX Rm (Capstone omits Rm from its reads)
            insn.kind = K_RETURN if (word & 0xF) == LR else K_INDIRECT
            insn.reads_lr = (word & 0xF) == LR
        elif (word & 0x0FFFFFF0) == 0x012FFF30:  # BLX Rm
            insn.kind = K_CALL_INDIRECT
            insn.writes_lr = True
        elif (word & 0x0F000000) == 0x0F000000:
            if (word & 0xFFFFFF) >= 0x80:  # Horizon SVC numbers are below 0x80
                return self._invalid(addr, False, word)
            insn.kind = K_SVC
            insn.svc = word & 0xFFFFFF
            insn.writes_lr = (
                False  # Capstone models LR_svc; user-mode LR survives
            )
        elif ARM_REG_PC in writes:
            # MOV PC, LR and LDM/POP with PC return; every other PC write is indirect.
            if (word & 0x0FFFFFFF) in (0x01A0F00E, 0x049DF004) or (
                (word & 0x0E108000) == 0x08108000 and ARM_REG_SP in reads
            ):
                insn.kind = K_RETURN
            else:
                insn.kind = K_INDIRECT
        if (word & 0x0FFF0FFF) == 0x0E1D0F70:
            insn.mrc_tls_rd = (word >> 12) & 0xF
        return insn

    def _decode_thumb(self, addr: int) -> Insn:
        if addr % 2 or not self.contains(addr, 2):
            return self._invalid(addr, True, 0)
        offset = addr - self.base
        half = struct.unpack_from("<H", self.image, offset)[0]
        cs = next(
            self._thumb.disasm(self.image[offset : offset + 4], addr, 1), None
        )
        if cs is None:
            return self._invalid(addr, True, half)
        size = cs.size
        word = (
            half
            if size == 2
            else struct.unpack_from("<I", self.image, offset)[0]
        )
        reads, writes = cs.regs_access()
        insn = Insn(
            addr,
            size,
            True,
            word,
            K_PLAIN,
            COND_AL,
            reads_lr=ARM_REG_LR in reads,
            writes_lr=ARM_REG_LR in writes,
            text=f"{cs.mnemonic} {cs.op_str}".strip(),
        )
        if size == 4:
            low = half
            high = word >> 16
            if (low & 0xF800) == 0xF000 and (
                high & 0xE800
            ) == 0xE800:  # BL / BLX imm pair
                offset22 = ((low & 0x7FF) << 12) | ((high & 0x7FF) << 1)
                if offset22 & 0x400000:
                    offset22 -= 0x800000
                target = addr + 4 + offset22
                if high & 0x1000:
                    target |= 1
                else:
                    target &= ~3
                insn.kind = K_CALL
                insn.target = target
                insn.writes_lr = True
            return insn
        if (half & 0xF000) == 0xD000 and (half & 0x0F00) not in (
            0x0E00,
            0x0F00,
        ):  # B<cond>
            offset8 = (half & 0xFF) << 1
            if offset8 & 0x100:
                offset8 -= 0x200
            insn.kind = K_BRANCH
            insn.cond = (half >> 8) & 0xF
            insn.target = (addr + 4 + offset8) | 1
        elif (half & 0xFF00) == 0xDF00:
            insn.kind = K_SVC
            insn.svc = half & 0xFF
            insn.writes_lr = False
        elif (half & 0xF800) == 0xE000:  # B
            offset11 = (half & 0x7FF) << 1
            if offset11 & 0x800:
                offset11 -= 0x1000
            insn.kind = K_BRANCH
            insn.target = (addr + 4 + offset11) | 1
        elif (half & 0xFF87) == 0x4700:  # BX Rm
            insn.kind = K_RETURN if ((half >> 3) & 0xF) == LR else K_INDIRECT
            insn.reads_lr = ((half >> 3) & 0xF) == LR
        elif (half & 0xFF87) == 0x4687:  # MOV PC, Rm
            insn.kind = K_RETURN if ((half >> 3) & 0xF) == LR else K_INDIRECT
        elif (half & 0xFF87) == 0x4780:  # BLX Rm
            insn.kind = K_CALL_INDIRECT
            insn.writes_lr = True
        elif (half & 0xFF00) == 0xBD00:  # POP {..., PC}
            insn.kind = K_RETURN
        elif (half & 0xF800) == 0x4800:  # LDR Rt, [PC, #imm8*4]
            insn.literal = ((addr + 4) & ~3) + (half & 0xFF) * 4
            insn.literal_size = 4
        elif (half & 0xF800) == 0xA000:  # ADR
            insn.adr = ((addr + 4) & ~3) + (half & 0xFF) * 4
        elif ARM_REG_PC in writes:
            insn.kind = K_INDIRECT
        return insn
