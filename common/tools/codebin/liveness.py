"""Backward LR liveness over the recovered instruction graph.

A patch that replaces an instruction with BL clobbers LR, which is only safe
where LR is dead right after that instruction. Anything the analysis cannot
see through (unresolved indirect jumps, paths leaving decoded code) counts as
reading LR, so "dead" answers are conservative.
"""

from collections import deque

from .decode import (
    K_BRANCH,
    K_CALL,
    K_CALL_INDIRECT,
    K_INDIRECT,
    K_RETURN,
    K_SVC,
)
from .descent import Disassembly


def successors(dis: Disassembly, addr: int) -> list[int] | None:
    """Intra-procedural successors; None when control leaves what we can see."""
    insn = dis.insns[addr]
    nxt = addr + insn.size
    out: list[int] = []
    falls = True
    if insn.kind == K_BRANCH:
        target = insn.target & ~1
        if (
            target in dis.functions
            or (target | 1) in dis.functions
            and insn.thumb
        ):
            return None  # tail call: the callee returns through LR
        out.append(target)
        falls = insn.conditional
    elif insn.kind == K_RETURN:
        if not insn.conditional:
            return []
    elif insn.kind == K_INDIRECT:
        targets = dis.jump_tables.get(addr)
        if targets is None:
            previous = dis.insns.get(addr - 4)
            if previous is None or previous.word != 0xE1A0E00F:
                return None
        else:
            out.extend(t & ~1 for t in targets)
            falls = insn.conditional
    elif insn.kind in (K_CALL, K_CALL_INDIRECT, K_SVC):
        pass
    if falls:
        out.append(nxt)
    for target in out:
        if target not in dis.insns:
            return None
    return out


def lr_live_out(dis: Disassembly) -> dict[int, bool]:
    """Maps every decoded instruction to whether LR is live after it."""
    succ: dict[int, list[int] | None] = {
        a: successors(dis, a) for a in dis.insns
    }
    preds: dict[int, list[int]] = {a: [] for a in dis.insns}
    for a, targets in succ.items():
        for t in targets or ():
            preds[t].append(a)

    def kills(a: int) -> bool:
        insn = dis.insns[a]
        return insn.writes_lr and not insn.conditional and not insn.reads_lr

    live_in = {a: dis.insns[a].reads_lr or succ[a] is None for a in dis.insns}
    work = deque(a for a, live in live_in.items() if live)
    while work:
        a = work.popleft()
        for p in preds[a]:
            if live_in[p] or kills(p):
                continue
            live_in[p] = True
            work.append(p)

    live_out = {}
    for a, targets in succ.items():
        live_out[a] = (
            True if targets is None else any(live_in[t] for t in targets)
        )
    return live_out
