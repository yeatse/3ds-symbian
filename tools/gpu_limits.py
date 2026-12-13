#!/usr/bin/env python3
"""Generate private VideoCore IV link benchmarks and read handset results."""

import argparse
import hashlib
import json
import re
import shutil
from pathlib import Path

from shader_corpus import collect
from shader_preflight import results

FRAG = "precision mediump float;\nvoid main(){ gl_FragColor=vec4(1.0); }\n"
KEYS = ("5433c9eb2daf5173", "5ebf4c520123a398", "b5c372df48fdc94f")


def synthetic(mode, count, kind="vec4", size=96):
    """Use all lanes in gl_Position and retain the same ALU chain per mode."""
    lines = [
        "attribute vec4 v0;",
        f"uniform {kind} u[{size}];",
        "void main(){",
        "vec4 s = v0;",
    ]
    index = "int(v0.x)"
    if mode == "uniform":
        lines.insert(1, "uniform int offset;")
        index = "offset"
    elif mode == "computed":
        index = "int(abs(v0.x * v0.y))"
    if mode == "cached":
        lines.append("vec4 row = u[int(v0.x)];")
    for i in range(count):
        if mode == "static":
            expr = f"u[{i}]"
        elif mode == "cached":
            expr = "row"
        else:
            offset = 0 if mode == "repeat" else i
            expr = f"u[{index} + {offset}]"
        if kind != "vec4":
            expr = f"vec4({expr})" if kind == "float" else (
                expr + (".xyxy" if kind == "vec2" else ".xyzx")
            )
        lines.append(f"s = s * v0.wzyx + {expr};")
    return "\n".join(lines + ["gl_Position = s;", "}", ""])


def reuse(vs):
    """Only rewrite three known straight-line blocks with splatted indices."""
    lines = vs.splitlines(keepends=True)
    blocks = 0
    for i in reversed(range(2, len(lines) - 7)):
        if lines[i].strip() != "a0.x = int((r1.xyyy).x);":
            continue
        if not re.fullmatch(
            r"r1\.xy = \(picaMul\(\(c\[93\]\.wwww\), \(v6\.([xyz])\1{3}\)\)\)\.xy;",
            lines[i - 2].strip(),
        ) or not lines[i - 1].strip().startswith("r1.w = "):
            raise ValueError("Unproven address equality")
        if lines[i + 1].strip() != "a0.y = int((r1.xyyy).y);":
            raise ValueError("Unexpected second address")
        loads = []
        for j in range(6):
            addr = "x" if j < 3 else "y"
            reg = 20 + j % 3
            slot = i + 2 + j
            token = f"c[{reg} + a0.{addr}]"
            name = f"bone{blocks}row{reg}"
            if token not in lines[slot] or "dot(" not in lines[slot]:
                raise ValueError("Unexpected matrix operation")
            if j < 3:
                loads.append(f"    vec4 {name} = {token};\n")
            lines[slot] = lines[slot].replace(token, name)
        lines[i + 2:i + 2] = loads
        blocks += 1
    if blocks != 3:
        raise ValueError("Expected three bones")
    return "".join(lines)


def cases(root):
    for row, vs, fs in collect([root]):
        if row["key"] in KEYS:
            yield row["key"], 18, vs, fs
            yield row["key"], 9, reuse(vs), fs
    for kind in ("vec4", "float", "vec2", "vec3"):
        for n in range(1, 33):
            yield kind, n, synthetic("attribute", n, kind), FRAG
    for mode in ("uniform", "computed", "repeat", "cached", "static"):
        for n in range(1, 129 if mode == "static" else 33):
            size = 128 if mode == "static" else 96
            yield mode, n, synthetic(mode, n, size=size), FRAG
    for n in (12, 15):
        for size in (16, 32, 64, 96, 120):
            yield f"capacity-{n}", size, synthetic("attribute", n, size=size), FRAG


def generate(root, output):
    private = Path.home() / "Developer/oot3d-local"
    if not output.resolve().is_relative_to(private.resolve()):
        raise ValueError("Use private storage")
    rows = []
    header = ["static const Case cases[] = {"]
    pairs = output / "pairs"
    pairs.mkdir(parents=True, exist_ok=False)
    for i, (group, n, vs, fs) in enumerate(cases(root), 1):
        digest = hashlib.sha256((vs + "\0" + fs).encode()).hexdigest()
        rows.append(dict(id=i, group=group, n=n, sha256=digest))
        for suffix, source in (("vert", vs), ("frag", fs)):
            (pairs / f"{i}.{suffix}").write_text(source)
        header.append(f"{{{i},0,{json.dumps(vs)},{json.dumps(fs)}}},")
    if len(rows) != 400:
        raise ValueError("Missing real shader pairs")
    data = json.dumps(rows, indent=2).encode()
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    (output / "manifest.json").write_bytes(data)
    header += ["};", f"constexpr int kLimitsId = {tag};"]
    src = Path(__file__).resolve().parents[1] / "gpucheck"
    for name in ("main.cpp", "batch.inc", "icon.svg", "CMakePresets.json",
                 "sdk-location.json", "symbian-project.json"):
        shutil.copyfile(src / name, output / name)
    cmake = (src / "CMakeLists.txt").read_text()
    (output / "CMakeLists.txt").write_text(
        cmake + "\ntarget_compile_definitions(ootgpu PRIVATE "
        "OOT_GPU_BATCH=1 OOT_GPU_LIMITS=1)\n"
    )
    config = (src / "symbian.toml").read_text()
    (output / "symbian.toml").write_text(
        config.replace("0, 1, 0", "0, 3, 0").replace(
            'caption = "ootgpu"', 'caption = "GPU Limits"'
        )
    )
    (output / "cases.h").write_text("\n".join(header) + "\n")
    print(len(rows), tag)


def report(data, log, simulator=False):
    """Keep repeated controls separate even if their sources are identical."""
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    renderer = "POWERVR EKA2L1" if simulator else "VideoCore IV HW"
    for marker in (f"limits_id {tag}", f"{renderer} 7937", "PASS 0"):
        if marker not in log.splitlines():
            raise ValueError(f"Missing {marker}")
    rows = json.loads(data)
    states = results(rows, log, key="id")
    groups = {}
    seen = {}
    for row in rows:
        stage = states[row["id"]]
        if seen.setdefault(row["sha256"], stage) != stage:
            print("Inconsistent duplicate at", row["id"])
        group = groups.setdefault(row["group"], {})
        group.setdefault(stage, []).append(row["n"])
    print(renderer, len(rows), "cases")
    for label, stages in groups.items():
        print(label, "passed", len(stages.get(0, [])))
        for stage, values in stages.items():
            if stage:
                print("  failed stage", stage, values)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--generate", type=Path, metavar="SHADERS")
    mode.add_argument("--report", type=Path, metavar="LOG")
    parser.add_argument("--simulator", action="store_true")
    args = parser.parse_args()
    if args.generate:
        generate(args.generate, args.project)
    else:
        report((args.project / "manifest.json").read_bytes(),
               args.report.read_text(errors="replace"), args.simulator)


if __name__ == "__main__":
    main()
