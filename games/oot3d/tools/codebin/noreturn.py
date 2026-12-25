"""Functions that never return, found by fixed-point iteration.

The instruction after an unconditional call to one of them starts a new
function: compilers place the next function right behind such calls.
"""

from .decode import (
    K_BRANCH,
    K_CALL,
    K_INDIRECT,
    K_RETURN,
    K_SVC,
)
from .descent import Disassembly

# ExitProcess, ExitThread, Break.
NORETURN_SVCS = (0x03, 0x09, 0x3C)


def _may_return(dis: Disassembly, entry: int, noreturn: set[int]) -> bool:
    seen = set()
    work = [entry]
    while work:
        addr = work.pop()
        while addr not in seen:
            seen.add(addr)
            insn = dis.insns.get(addr)
            if insn is None or insn.thumb:
                return True  # left what the descent decoded: assume it returns
            nxt = addr + insn.size
            if insn.kind == K_RETURN:
                return True
            if insn.kind == K_BRANCH:
                target = insn.target & ~1
                if target in dis.functions:
                    if target not in noreturn:
                        return True  # tail call into a returning function
                else:
                    work.append(target)
                if not insn.conditional:
                    break
            elif insn.kind == K_INDIRECT:
                targets = dis.jump_tables.get(addr)
                if targets is None:
                    previous = dis.insns.get(addr - 4)
                    if previous is None or previous.word != 0xE1A0E00F:
                        return True
                else:
                    work.extend(t & ~1 for t in targets)
                    if not insn.conditional:
                        break
            elif insn.kind == K_CALL and not insn.conditional:
                if insn.target in noreturn:
                    break
            elif insn.kind == K_SVC and not insn.conditional:
                if insn.svc in NORETURN_SVCS:
                    break
            addr = nxt
    return False


def noreturn_functions(dis: Disassembly) -> set[int]:
    entries = sorted(f for f in dis.functions if not f & 1)
    noreturn: set[int] = set()
    changed = True
    while changed:
        changed = False
        for entry in entries:
            if entry not in noreturn and not _may_return(dis, entry, noreturn):
                noreturn.add(entry)
                changed = True
    return noreturn


def entries_after_noreturn_calls(
    dis: Disassembly, noreturn: set[int]
) -> set[int]:
    return {
        insn.addr + 4
        for insn in dis.insns.values()
        if insn.kind == K_CALL
        and not insn.conditional
        and not insn.thumb
        and insn.target in noreturn
        and insn.addr + 4 in dis.insns
    }
