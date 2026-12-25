"""Human-readable audit report (analysis_report.txt)."""

from collections import Counter

from patch_format import ORIG_IMAGE_BASE, PatchType, RelocType

from . import reviewed
from .decode import K_RETURN
from .descent import M_ARM, M_DATA, M_THUMB, M_UNKNOWN, Disassembly
from .findings import Findings

MAX_LISTED = 40


def _hex_counts(counter: Counter) -> str:
    return ", ".join(
        f"{key:#04x}x{count}" for key, count in sorted(counter.items())
    )


def render(layout: dict, image_end: int, dis: Disassembly, f: Findings) -> str:
    out: list[str] = []
    w = out.append
    w("SM3DL code.bin static analysis")
    w("=" * 30)
    w("")
    w("Layout")
    for name in ("text", "rodata", "data"):
        seg = layout[name]
        w(
            f"  .{name:<7} {seg['address']:#010x}  {seg['pages']:4} pages  {seg['size']:9} bytes"
        )
    w(
        f"  .bss     {layout['bss_size']:9} bytes; orig_img_end {image_end:#010x}"
    )
    w("")

    marks = Counter(dis.marks)
    total = len(dis.marks)
    w(".text classification")
    for mark, name in (
        (M_ARM, "ARM code"),
        (M_THUMB, "Thumb code"),
        (M_DATA, "literal/data"),
        (M_UNKNOWN, "unknown"),
    ):
        w(
            f"  {name:<13} {marks[mark]:9} bytes  {100 * marks[mark] / total:6.2f}%"
        )
    w(
        f"  functions {len(dis.functions)} (Thumb {sum(1 for e in dis.functions if e & 1)}), "
        f"instructions {len(dis.insns)}, literal words {len(dis.literals)}"
    )
    w(
        f"  jump tables {len(dis.jump_tables)}, unresolved indirect jumps {len(dis.unresolved_indirect)}, "
        f"rejected speculative seeds {dis.seeds_rejected}"
    )
    if dis.trusted_stops:
        w(f"  trusted-path stops {len(dis.trusted_stops)}:")
        for addr, why in dis.trusted_stops[:MAX_LISTED]:
            w(f"    {addr:#010x} {why}")
    w("")

    patch_counts = Counter(p.type for p in f.patches)
    w("SVC")
    w(
        f"  sites {len(f.svc_sites)} (Thumb {sum(s.insn.thumb for s in f.svc_sites)}, "
        f"conditional {sum(s.insn.conditional for s in f.svc_sites)})"
    )
    w(f"  by number: {_hex_counts(Counter(s.insn.svc for s in f.svc_sites))}")
    w(f"  LR dead -> SVC_INLINE_BL: {patch_counts[PatchType.SVC_INLINE_BL]}")
    wrappers = [
        s
        for s in f.svc_sites
        if s.wrapper_entry is not None and s.patch is not None
    ]
    w(
        f"  LR live in leaf wrapper -> SVC_WRAPPER_B: {len(wrappers)} "
        f"({_hex_counts(Counter(s.insn.svc for s in wrappers))})"
    )
    for s in wrappers:
        body = []
        a = s.wrapper_entry
        while True:
            insn = dis.insns[a]
            body.append(insn.text.split()[0])
            if a > s.insn.addr and insn.kind == K_RETURN:
                break
            a += insn.size
        w(
            f"    wrapper {s.wrapper_entry:#010x} svc {s.insn.svc:#04x}: {'; '.join(body)}"
        )
    unhandled = [s for s in f.svc_sites if s.patch is None]
    w(f"  unhandled: {len(unhandled)}")
    for s in unhandled:
        w(f"    {s.insn.addr:#010x} svc {s.insn.svc:#04x}: {s.problem}")
    w("")

    w("MRC p15,0,Rd,c13,c0,3")
    w(
        f"  sites {len(f.mrc_sites)} (conditional {sum(s.insn.conditional for s in f.mrc_sites)}); "
        f"Rd: {', '.join(f'r{k}x{v}' for k, v in sorted(Counter(s.insn.mrc_tls_rd for s in f.mrc_sites).items()))}"
    )
    w(
        f"  TLS_TAIL_B: {patch_counts[PatchType.TLS_TAIL_B]}, "
        f"TLS_INLINE_BL: {patch_counts[PatchType.TLS_INLINE_BL]}, "
        f"TLS_SITE_B: {patch_counts[PatchType.TLS_SITE_B]}"
    )
    live = [s for s in f.mrc_sites if s.lr_live]
    w(f"  inline MRC with LR live: {'yes' if live else 'no'} ({len(live)})")
    for s in live:
        kind = s.patch.type.name if s.patch else s.problem
        w(f"    {s.insn.addr:#010x} {s.insn.text}: {kind}")
    unhandled = [s for s in f.mrc_sites if s.patch is None]
    w(f"  unhandled: {len(unhandled)}")
    for s in unhandled:
        w(f"    {s.insn.addr:#010x} {s.insn.text}: {s.problem}")
    w("")

    w("SVC/MRC encodings in undecoded .text (unpatched if they are code)")
    w(f"  {len(f.undecoded_sites)}")
    for addr, kind in f.undecoded_sites:
        w(f"    {addr:#010x} {kind}")
    w("")

    reloc_counts = Counter(r.type for r in f.relocations)
    w("Relocations")
    for kind in RelocType:
        w(f"  {kind.name:<14} {reloc_counts[kind]}")
    w(f"  total {len(f.relocations)}")
    callbacks = sum(p.reason == reviewed.CALLBACK_REASON for p in f.pointers)
    data = sum(p.reason.startswith(reviewed.DATA_REASON) for p in f.pointers)
    w(f"  reviewed callbacks: {callbacks}, data words left intact: {data}")
    w("  in-image values by source:confidence after review:")
    w("    relocated: high, plus literal/rodata/data still flagged as pointing into undecoded .text")
    for key, count in sorted(f.raw_counts.items()):
        w(f"    {key:<20} {count}")
    low = [p for p in f.pointers if p.confidence == "low"]
    reasons = Counter(p.reason for p in low)
    for reason, count in reasons.most_common():
        w(f"    low: {reason}: {count}")
    notable = [
        p
        for p in low
        if p.region in ("literal", "data")
        and "16-bit" not in p.reason
        and not p.reason.startswith(reviewed.DATA_REASON)
    ]
    w(
        f"  low-confidence literal/data values ({len(notable)}; full list in pointers.tsv):"
    )
    for p in notable[:MAX_LISTED]:
        w(f"    {p.addr:#010x} ({p.region}) = {p.value:#010x}  {p.reason}")
    if len(notable) > MAX_LISTED:
        w(f"    ... {len(notable) - MAX_LISTED} more")
    w(
        f"  0x08000000 literals: {len(f.heap_literals)}, relocated as REGION_BASE APP_HEAP: "
        f"{sum(1 for _, e in f.heap_literals if e)}"
    )
    for addr, emitted in f.heap_literals:
        w(
            f"    {addr:#010x} {'REGION_BASE APP_HEAP' if emitted else 'left alone (not near a ControlMemory call)'}"
        )
    w(f"  VRAM bank literals, relocated as REGION_BASE VRAM: {len(f.vram_literals)}")
    for e in f.vram_literals:
        w(f"    {e.img_offset + ORIG_IMAGE_BASE:#010x} VRAM + {e.addend:#x}")
    w(
        f"  MOV Rd, #region base: {len(f.region_immediates)}, patched as REGION_BASE_SITE: "
        f"{sum(1 for *_, r in f.region_immediates if r is not None)}"
    )
    for addr, value, region in f.region_immediates:
        if region is not None:
            w(f"    {addr:#010x} {value:#010x} REGION_BASE_SITE {region.name}")
    w(
        f"  fixed-region range checks: {len(f.region_checks)}, patched as REGION_IMM_SITE: "
        f"{sum(1 for *_, hit in f.region_checks if hit)}"
    )
    for addr, value, region, hit in f.region_checks:
        w(
            f"    {addr:#010x} #{value:#010x} {region.name} "
            f"{'REGION_IMM_SITE' if hit else 'left alone (not a recognised range check)'}"
        )
    w(f"  functions that never return: {len(f.noreturn)}")
    w(
        f"  MOV Rd, #imm with an in-image value (informational, not relocated): {len(f.synthesized)}"
    )
    w("")
    w(
        "Outputs: sm3dl.reloc, sm3dl.patch (offsets relative to "
        f"{ORIG_IMAGE_BASE:#x}); see tools/patch_format.py."
    )
    return "\n".join(out) + "\n"
