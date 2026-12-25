#!/usr/bin/env python3
"""Summarize E:\\sm3dl\\profile.bin from the runtime's cpu_profile sampler.

Each sample is weighted by the CPU time its thread used since the previous
1 ms tick. Runtime PCs resolve against the ELF, guest PCs map back to
original addresses, and PCs in DLLs (GL driver, euser kernel calls) are
named by module and charged to the nearest runtime caller found on the
stack. With export and import records (0.4.63+), DLL PCs also resolve to the
nearest exported function: export ordinals are named from the SDK's .dso
proxies, and the EXE's .got.plt slots from its own ELF relocations.
"""

import argparse
import bisect
import collections
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path

RECORD = struct.Struct("<BBHIII")
SAMPLE, THREAD, ANCHOR, TICK, CALLERS, MODULE, EXPORT, IMPORT = range(8)
MODULES = ("GLESv2", "EGL", "euser", "libc")
DSO_NAMES = ("libglesv2", "libegl", "euser", "libc")
NAME_SPAN = 0x10000  # farther than this from a known entry stays unnamed
MODULE_SPAN = 0x400000
GUEST_BASE = 0x00100000
GUEST_END = 0x005CE000
ANCHOR_SYMBOL = "sm3dl::profile::Start(int)"


def read_records(data):
    """Splits a profile into records, dropping a truncated tail."""
    usable = len(data) - len(data) % RECORD.size
    return [RECORD.unpack_from(data, i) for i in range(0, usable, RECORD.size)]


def load_symbols(elf):
    """Returns sorted (address, size, name) text symbols from the ELF."""
    nm = shutil.which("arm-none-eabi-nm") or "nm"
    out = subprocess.run(
        [nm, "-C", "-n", "-S", "--defined-only", str(elf)],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    return parse_nm(out)


def parse_nm(text):
    """Parses `nm -C -n -S` output into sorted text symbols."""
    symbols = []
    for line in text.splitlines():
        parts = line.split(maxsplit=3)
        if len(parts) == 4 and parts[2] in "tTwW":
            symbols.append((int(parts[0], 16) & ~1, int(parts[1], 16), parts[3]))
    symbols.sort()
    return symbols


def _readelf():
    return shutil.which("arm-none-eabi-readelf") or "readelf"


def parse_dso(text):
    """Maps export ordinal to name from `readelf --dyn-syms` of a proxy .dso.

    Proxy stubs are 4 bytes each, laid out in ordinal order from ordinal 1.
    """
    stubs = []
    for line in text.splitlines():
        m = re.match(r"\s*\d+: ([0-9a-f]{8})\s+\d+ FUNC\s+\S+\s+\S+\s+\d+ (\S+)", line)
        if m:
            stubs.append((int(m.group(1), 16), m.group(2).split("@")[0]))
    if not stubs:
        return {}
    base = min(v for v, _ in stubs)
    return {(v - base) // 4 + 1: name for v, name in stubs}


def load_dso_names(sdk):
    """Returns {module index: {ordinal: name}} from the SDK proxies."""
    out = {}
    for i, name in enumerate(DSO_NAMES):
        path = Path(sdk) / "proxies" / name / f"{name}.dso"
        if path.exists():
            text = subprocess.run(
                [_readelf(), "--dyn-syms", "-W", str(path)],
                check=True,
                capture_output=True,
                text=True,
            ).stdout
            out[i] = parse_dso(text)
    return out


def parse_plt_relocs(text):
    """Maps ELF .got.plt slot address to imported name (`readelf -r`)."""
    out = {}
    for line in text.splitlines():
        m = re.match(r"([0-9a-f]{8})\s+[0-9a-f]+\s+R_ARM_JUMP_SLOT\s+[0-9a-f]+\s+(\S+)", line)
        if m:
            out[int(m.group(1), 16)] = m.group(2).split("@")[0]
    return out


def load_plt_relocs(elf):
    text = subprocess.run(
        [_readelf(), "-r", "-W", str(elf)], check=True, capture_output=True, text=True
    ).stdout
    return parse_plt_relocs(text)


def short(name):
    """Drops template arguments and parameter lists from a demangled name."""
    name = name.replace("(anonymous namespace)::", "")
    out, depth = [], 0
    for ch in name.split("(", 1)[0] or name:
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth = max(depth - 1, 0)
        elif depth == 0:
            out.append(ch)
    return "".join(out).replace("std::__symbian::", "std::")


def thread_names(records):
    """Maps thread index to the name in its THREAD record."""
    out = {}
    for kind, thread, _, a, b, c in records:
        if kind == THREAD:
            raw = struct.pack("<III", a, b, c).split(b"\0")[0]
            out[thread] = raw.decode("ascii", "replace")
    return out


class Resolver:
    """Maps runtime PCs to names."""

    def __init__(self, symbols, anchor_pc, guest_delta, modules=()):
        self.starts = [s[0] for s in symbols]
        self.symbols = symbols
        anchor = next((s for s in symbols if s[2] == ANCHOR_SYMBOL), None)
        if anchor is None:
            raise ValueError(f"{ANCHOR_SYMBOL} not in the symbol table")
        self.delta = (anchor_pc & ~1) - anchor[0]
        self.guest_delta = guest_delta
        self.modules = sorted(modules)  # (ordinal 1 address, name)
        self.names = []  # sorted (address, name) of DLL entry points
        self.name_starts = []

    def add_names(self, pairs):
        """Adds DLL entry points as (address, name)."""
        merged = dict(self.names)
        for addr, name in pairs:
            if addr:
                merged.setdefault(addr & ~1, name)
        self.names = sorted(merged.items())
        self.name_starts = [a for a, _ in self.names]

    def entry(self, pc):
        """Nearest DLL entry point at or below pc, as name+offset."""
        i = bisect.bisect_right(self.name_starts, pc & ~1) - 1
        if i < 0:
            return None
        addr, name = self.names[i]
        off = (pc & ~1) - addr
        return f"{name}+{off:#x}" if off < NAME_SPAN else None

    def entry_name(self, pc):
        """Like entry() without the offset."""
        e = self.entry(pc)
        return e.rsplit("+", 1)[0] if e else None

    def host(self, pc):
        """Returns the runtime function containing pc, or None."""
        if not pc:
            return None
        addr = ((pc & ~1) - self.delta) & 0xFFFFFFFF
        i = bisect.bisect_right(self.starts, addr) - 1
        if i < 0:
            return None
        start, size, name = self.symbols[i]
        return short(name) if addr < start + (size or 0x1000) else None

    def module(self, pc):
        """Names the DLL whose ordinal 1 lies closest below pc."""
        best = None
        for addr, name in self.modules:
            if addr <= pc < addr + MODULE_SPAN:
                best = name
        return best or "ext"

    def place(self, pc, guest_bucket):
        """Names where pc is: runtime symbol, guest bucket or module."""
        if not pc:
            return "(no context)"
        found = self.host(pc)
        if found:
            return found
        orig = (pc - self.guest_delta) & 0xFFFFFFFF
        if GUEST_BASE <= orig < GUEST_END:
            return f"guest:{orig & ~(guest_bucket - 1):08x}"
        named = self.entry_name(pc)
        if named:
            return f"[{named}]"
        return f"[{self.module(pc)}]"

    def owner(self, pc, lr, callers):
        """Runtime function that owns a sample, through LR or the stack."""
        for addr in (pc, *callers, lr):
            found = self.host(addr)
            if found:
                return found
        return None


def samples(records):
    """Yields (thread, weight, t_ms, pc, lr, callers) with stack callers attached."""
    pending = None
    for kind, thread, weight, a, b, c in records:
        if kind == CALLERS and pending:
            pending = (*pending[:5], tuple(x for x in (a, b, c) if x))
        elif kind == SAMPLE:
            if pending:
                yield pending
            pending = (thread, weight, a, b, c, ())
    if pending:
        yield pending


def summarize(records, resolver, start_s=None, end_s=None, guest_bucket=0x100):
    """Totals sample weights inside a perf-uptime span.

    Returns (totals, flat, owned): µs per thread, and per thread Counters of
    µs by place and by (runtime owner, place) for time spent outside the exe.
    """
    names = thread_names(records)
    ticks = [(a, b) for kind, _, _, a, b, _ in records if kind == TICK and b]
    offset = ticks[0][1] - ticks[0][0] if ticks else 0
    totals = collections.Counter()
    flat = collections.defaultdict(collections.Counter)
    owned = collections.defaultdict(collections.Counter)
    for thread, weight, t_ms, pc, lr, callers in samples(records):
        uptime = (t_ms + offset) / 1000
        if start_s is not None and uptime < start_s:
            continue
        if end_s is not None and uptime >= end_s:
            continue
        tname = names.get(thread, "?")
        place = resolver.place(pc, guest_bucket)
        totals[tname] += weight
        flat[tname][place] += weight
        if place.startswith("["):
            owner = resolver.owner(0, lr, callers) or "?"
            owned[tname][(owner, place)] += weight
    return totals, flat, owned


def calibrated_names(exports, imports, dso_names):
    """Names export ordinals from the SDK proxies, corrected by the imports.

    The SDK's .dso ordinals can drift from the handset firmware's. Imports
    whose address is also an export pin `firmware ordinal - .dso index` at
    that ordinal; other ordinals use the nearest pin below (or above).
    """
    inverse = {m: {n: o for o, n in d.items()} for m, d in dso_names.items()}
    pins = collections.defaultdict(list)
    by_addr = {addr: (m, o) for m, o, addr in exports}
    for addr, name in imports.items():
        if addr in by_addr:
            m, o = by_addr[addr]
            index = inverse.get(m, {}).get(name)
            if index is not None:
                pins[m].append((o, o - index))
    out = {}
    for m, o, _ in exports:
        if m not in dso_names or not pins[m]:
            continue
        pin = sorted(pins[m])
        i = bisect.bisect_right(pin, (o, float("inf"))) - 1
        shift = pin[max(i, 0)][1]
        name = dso_names[m].get(o - shift)
        if name:
            out[(m, o)] = "~" + name  # inferred, unlike exact import names
    return out


def build_resolver(records, symbols, dso_names=None, plt=None):
    """Creates a Resolver from the anchor, module, export and import records."""
    anchor = next((r for r in records if r[0] == ANCHOR), None)
    if anchor is None:
        raise ValueError("no anchor record: not a cpu_profile file")
    modules = [
        (r[3], MODULES[r[1]] if r[1] < len(MODULES) else f"mod{r[1]}")
        for r in records
        if r[0] == MODULE
    ]
    resolver = Resolver(symbols, anchor[4], anchor[5], modules)
    imports = {}
    for kind, _, _, a, b, _ in records:
        if kind == IMPORT and plt:
            name = plt.get((a - resolver.delta) & 0xFFFFFFFF)
            if name:
                imports[b & ~1] = name
    exports = [(m, a, b & ~1) for kind, m, _, a, b, _ in records if kind == EXPORT]
    names = calibrated_names(exports, imports, dso_names or {})
    pairs = list(imports.items())
    for module, ordinal, addr in exports:
        label = MODULES[module] if module < len(MODULES) else f"mod{module}"
        pairs.append((addr, names.get((module, ordinal), f"{label}#{ordinal}")))
    # Imports name exactly what the EXE calls: let them win over ordinals.
    resolver.add_names(pairs)
    return resolver


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument(
        "--elf", type=Path, default=Path("runtime/.symbian/build/sm3dl.elf")
    )
    parser.add_argument("--from", dest="start", type=float, help="uptime s")
    parser.add_argument("--to", dest="end", type=float, help="uptime s")
    parser.add_argument("--top", type=int, default=25)
    parser.add_argument("--threads", default="gpu")
    parser.add_argument(
        "--sdk",
        type=Path,
        default=Path(os.environ.get("SYMBIAN_SDK", Path.home() / "symbian-sdk")),
        help="SDK whose proxies/*.dso name export ordinals",
    )
    args = parser.parse_args()

    records = read_records(args.profile.read_bytes())
    resolver = build_resolver(
        records,
        load_symbols(args.elf),
        load_dso_names(args.sdk),
        load_plt_relocs(args.elf),
    )
    totals, flat, owned = summarize(records, resolver, args.start, args.end)
    print(f"records {len(records)}")
    for tname, us in totals.most_common():
        print(f"{tname:12s} {us / 1000:10.1f} ms")
    wanted = args.threads.split(",")
    for tname in totals:
        if not any(tname.startswith(w) for w in wanted):
            continue
        total = totals[tname] or 1
        print(f"\n== {tname}  {total / 1000:.1f} ms: by place")
        for name, us in flat[tname].most_common(args.top):
            print(f"{us / 1000:9.1f} ms {100 * us / total:5.1f}%  {name}")
        print(f"\n== {tname}: outside the exe, by runtime caller")
        for (owner, place), us in owned[tname].most_common(args.top):
            print(f"{us / 1000:9.1f} ms {100 * us / total:5.1f}%  {place} <- {owner}")


if __name__ == "__main__":
    main()
