#!/usr/bin/env python3
"""Generate private VideoCore IV draw benchmarks and read handset results."""

import argparse
import hashlib
import json
import re
import shutil
from pathlib import Path

from gpu_limits import synthetic

FRAG_SOLID = "precision mediump float;\nvoid main(){ gl_FragColor=vec4(1.0); }\n"
FRAG_VARYING = (
    "precision mediump float;\n"
    "varying vec4 v_color;\n"
    "void main(){ gl_FragColor=v_color; }\n"
)
STAGES = ("ok", "vs", "fs", "link", "pre", "draw")
KEEP_VARYINGS_2 = frozenset({"v_color", "v_tc0"})


def _skin_block_match(lines, idx):
    """Match one straight-line skin block (raw or ReuseSkinRows) at idx."""
    m_v6 = re.fullmatch(
        r"(\s*)r1\.xy = \(picaMul\(\(c\[93\]\.wwww\), \(v6\.([xyzw])\2{3}\)\)\)"
        r"\.xy;",
        lines[idx].rstrip("\r\n"),
    )
    if not m_v6 or idx + 9 >= len(lines):
        return None
    indent, lane = m_v6.group(1), m_v6.group(2)
    s = [line.strip() for line in lines[idx : idx + 15]]
    if (
        s[1] != f"r1.w = (picaMul((c[94].wwww), (v7.{lane * 4}))).w;"
        or s[2] != "a0.x = int((r1.xyyy).x);"
        or s[3] != "a0.y = int((r1.xyyy).y);"
    ):
        return None
    cursor = 4
    reused = re.fullmatch(r"vec4 bone\d+row20 = c\[20 \+ a0\.x\];", s[cursor])
    if reused:
        prefix = s[cursor].split()[1][:-2]
        if (
            s[cursor + 1] != f"vec4 {prefix}21 = c[21 + a0.x];"
            or s[cursor + 2] != f"vec4 {prefix}22 = c[22 + a0.x];"
        ):
            return None
        rows_x = [f"{prefix}{r}.xyzw" for r in (20, 21, 22)]
        rows_y = rows_x
        cursor += 3
    else:
        rows_x = [f"c[{r} + a0.x].xyzw" for r in (20, 21, 22)]
        rows_y = [f"c[{r} + a0.y].xyzw" for r in (20, 21, 22)]
    expected_dots = [
        f"r3.x = (vec4(dot(({rows_x[0]}), (r15.xyzw)))).x;",
        f"r3.y = (vec4(dot(({rows_x[1]}), (r15.xyzw)))).y;",
        f"r3.z = (vec4(dot(({rows_x[2]}), (r15.xyzw)))).z;",
        f"r4.x = (vec4(dot(({rows_y[0]}).xyz, (r14.xyzw).xyz))).x;",
        f"r4.y = (vec4(dot(({rows_y[1]}).xyz, (r14.xyzw).xyz))).y;",
        f"r4.z = (vec4(dot(({rows_y[2]}).xyz, (r14.xyzw).xyz))).z;",
    ]
    if cursor + 6 > len(s) or s[cursor : cursor + 6] != expected_dots:
        return None
    dot_end = idx + cursor + 6
    acc_end = dot_end
    if (
        cursor + 8 <= len(s)
        and s[cursor + 6] == "r8.xyzw = ((r1.wwww) * (r3.xyzw) + (r8.xyzw)).xyzw;"
        and s[cursor + 7]
        == "r11.xyzw = ((r1.wwww) * (r4.xyzw) + (r11.xyzw)).xyzw;"
    ):
        acc_end = dot_end + 2
    return indent, lane, idx + 3, dot_end, acc_end


def _rewrite_skin(vs, mode, max_blocks=None):
    """Rewrite skin blocks in raw or ReuseSkinRows vertex shaders."""
    lines = vs.splitlines(keepends=True)
    matches = []
    i = 0
    while i < len(lines):
        m = _skin_block_match(lines, i)
        if m:
            matches.append((i, *m))
            i = m[4]
        else:
            i += 1
    if not matches:
        raise ValueError("No skin blocks found")
    if max_blocks is not None:
        matches = matches[:max_blocks]
    if mode in ("direct", "helper", "inline_direct") and any(
        m[4] == m[5] for m in matches
    ):
        raise ValueError("Missing r8/r11 accumulation lines after skin block")

    for _start, indent, _lane, a0y_idx, dot_end, acc_end in reversed(matches):
        if mode == "inline_direct":
            repl = []
            for row, comp in zip((20, 21, 22), "xyz"):
                repl.append(
                    f"{indent}r8.{comp} += r1.w * dot(c[{row} + a0.x], r15);\n"
                )
            for row, comp in zip((20, 21, 22), "xyz"):
                repl.append(
                    f"{indent}r11.{comp} += r1.w * "
                    f"dot(c[{row} + a0.y].xyz, r14.xyz);\n"
                )
            lines[a0y_idx + 1 : acc_end] = repl
            continue

        del lines[a0y_idx]
        adj = -1
        if mode == "interleave":
            repl = []
            for row, comp in zip((20, 21, 22), "xyz"):
                repl.append(f"{indent}srow = c[{row} + a0.x];\n")
                repl.append(f"{indent}r3.{comp} = dot(srow, r15);\n")
                repl.append(f"{indent}r4.{comp} = dot(srow.xyz, r14.xyz);\n")
            lines[a0y_idx : dot_end + adj] = repl
        elif mode == "direct":
            repl = []
            for row, comp in zip((20, 21, 22), "xyz"):
                repl.append(f"{indent}srow = c[{row} + a0.x];\n")
                repl.append(f"{indent}r8.{comp} += r1.w * dot(srow, r15);\n")
                repl.append(
                    f"{indent}r11.{comp} += r1.w * dot(srow.xyz, r14.xyz);\n"
                )
            lines[a0y_idx : acc_end + adj] = repl
        elif mode == "helper":
            repl = [
                f"{indent}skinRow(c[{row} + a0.x], r1.w, r15, r14.xyz, "
                f"r8.{comp}, r11.{comp});\n"
                for row, comp in zip((20, 21, 22), "xyz")
            ]
            lines[a0y_idx : acc_end + adj] = repl
        else:
            raise ValueError(f"Unknown skin rewrite mode {mode}")

    text = "".join(lines)
    if mode in ("interleave", "direct"):
        text = text.replace("void run() {\n", "void run() {\n  vec4 srow;\n", 1)
    elif mode == "helper":
        helper = (
            "void skinRow(vec4 row, float w, vec4 p, vec3 n, "
            "inout float px, inout float nx) {\n"
            "  px += w * dot(row, p);\n"
            "  nx += w * dot(row.xyz, n);\n"
            "}\n"
        )
        text = text.replace("void run() {\n", helper + "void run() {\n", 1)
    return text


def interleave_skin(vs, max_blocks=None):
    """Replace bone row arrays with one sequential vec4 srow per row."""
    return _rewrite_skin(vs, "interleave", max_blocks=max_blocks)


def direct_skin(vs):
    """Sequential vec4 srow plus direct accumulation into r8 and r11."""
    return _rewrite_skin(vs, "direct")


def inline_direct_skin(vs):
    """Direct accumulation into r8 and r11 with inline c[20..22+a0] reads."""
    return _rewrite_skin(vs, "inline_direct")


def helper_skin(vs):
    """Pass c[row + a0.x] directly into a helper function with no local row."""
    return _rewrite_skin(vs, "helper")


def add_fourth_bone(vs):
    """Duplicate the 3rd-bone block of a 3-bone shader as a 4th bone."""
    lines = vs.splitlines(keepends=True)
    for i in range(len(lines)):
        m = _skin_block_match(lines, i)
        if m and m[1] == "z":
            block = [
                line.replace("v6.zzzz", "v6.wwww").replace("v7.zzzz", "v7.wwww")
                for line in lines[i : m[4]]
            ]
            lines[m[4] : m[4]] = block
            return "".join(lines)
    raise ValueError("Missing z-lane 3rd bone block")


def _find_matching_paren(text, open_idx):
    """Return index of matching ')' for '(' at open_idx."""
    depth = 0
    for idx in range(open_idx, len(text)):
        if text[idx] == "(":
            depth += 1
        elif text[idx] == ")":
            depth -= 1
            if depth == 0:
                return idx
    raise ValueError("Unbalanced parentheses")


def _unwrap_vec4_scalar(line):
    """Unwrap (vec4(dot(...))).x or (vec4(inversesqrt(...))).w on scalars."""
    while True:
        m = re.search(r"\(vec4\((dot|inversesqrt|1\.0 / )\(", line)
        if not m:
            m = re.search(r"\(vec4\((dot|inversesqrt)\(", line)
        if not m:
            m = re.search(r"\(vec4\(1\.0 / ", line)
        if not m:
            return line
        outer_open = m.start()
        outer_close = _find_matching_paren(line, outer_open)
        suffix = line[outer_close + 1 : outer_close + 3]
        if len(suffix) != 2 or suffix[0] != "." or suffix[1] not in "xyzw":
            return line
        if (
            outer_close + 3 < len(line)
            and line[outer_close + 3] not in " ;)"
        ):
            return line
        inner = line[outer_open + 1 : outer_close]
        if not inner.startswith("vec4(") or not inner.endswith(")"):
            return line
        expr = inner[5:-1]
        line = line[:outer_open] + expr + line[outer_close + 3 :]


def _split_pica_mul(line):
    """Find (picaMul((A), (B))).mask in line; return (start, end, a, b, mask)."""
    idx = line.find("(picaMul(")
    if idx < 0:
        return None
    outer_close = _find_matching_paren(line, idx)
    call_open = idx + len("(picaMul")
    call_close = _find_matching_paren(line, call_open)
    if call_close + 1 != outer_close:
        return None
    # Split top-level comma inside picaMul(A, B).
    depth = 0
    comma = -1
    for p in range(call_open + 1, call_close):
        ch = line[p]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == "," and depth == 0:
            comma = p
            break
    if comma < 0:
        return None
    arg_a = line[call_open + 1 : comma].strip()
    arg_b = line[comma + 1 : call_close].strip()
    m_mask = re.match(r"\.([xyzw]{1,4})", line[outer_close + 1 :])
    if not m_mask:
        return None
    end = outer_close + 1 + len(m_mask.group(0))
    return idx, end, arg_a, arg_b, m_mask.group(1)


def _uses_hazard(expr, hazards):
    """Return True if expr references any hazardous reg.lane (from rcp/rsq)."""
    for item in hazards:
        reg, lane = item.split(".")
        for swiz in re.findall(rf"\b{reg}\.([xyzw]+)", expr):
            if lane in swiz:
                return True
        if re.search(rf"\b{reg}\b(?!\.)", expr):
            return True
    return False


def _rewrite_pica_mul_line(line, hazards, keep_mul):
    """Rewrite picaMul calls on a single body line."""
    # Update hazard set after checking RHS.
    parsed = _split_pica_mul(line)
    m_assign = re.match(r"^(\s*)(r\d+)\.([xyzw]{1,4})\s*=\s*(.+);$", line)
    if parsed:
        start, end, arg_a, arg_b, mask = parsed
        needs_guard = _uses_hazard(arg_a, hazards) or _uses_hazard(
            arg_b, hazards
        )
        if not needs_guard:
            if not keep_mul:
                line = (
                    line[:start]
                    + f"({arg_a} * {arg_b}).{mask}"
                    + line[end:]
                )
            elif len(mask) == 1:
                line = (
                    line[:start]
                    + f"mulLane({arg_a}.{mask}, {arg_b}.{mask})"
                    + line[end:]
                )
            elif len(mask) in (2, 3):
                lanes = ", ".join(
                    f"mulLane({arg_a}.{c}, {arg_b}.{c})" for c in mask
                )
                line = (
                    line[:start]
                    + f"vec{len(mask)}({lanes})"
                    + line[end:]
                )
    if m_assign:
        reg, wmask = m_assign.group(2), m_assign.group(3)
        rhs = m_assign.group(4)
        if "inversesqrt(" in rhs or "1.0 /" in rhs:
            for c in wmask:
                hazards.add(f"{reg}.{c}")
        else:
            for c in wmask:
                hazards.discard(f"{reg}.{c}")
    return line


def clean_vs(vs, keep_mul=False, keep_varyings=None):
    """Inline run(), move live temps to main(), simplify dead cc/picaMul."""
    lines = vs.splitlines(keepends=True)
    m_run_start = next(
        (i for i, l in enumerate(lines) if l == "void run() {\n"), None
    )
    m_main_start = next(
        (i for i, l in enumerate(lines) if l == "void main() {\n"), None
    )
    if m_run_start is None or m_main_start is None:
        raise ValueError("Expected void run() and void main()")

    header_lines = lines[:m_run_start]
    run_end = m_main_start - 1
    if lines[run_end] != "}\n":
        raise ValueError("Expected closing brace before main()")
    run_body = lines[m_run_start + 1 : run_end]
    if run_body and run_body[-1].strip() == "return;":
        run_body = run_body[:-1]
    if any(re.search(r"\breturn\b", l) for l in run_body):
        raise ValueError("Unexpected early return inside run()")

    main_tail = [
        l for l in lines[m_main_start + 1 :] if l.strip() != "run();"
    ]
    if not main_tail or main_tail[-1].strip() != "}":
        raise ValueError("Expected closing brace of main()")
    main_tail_body = main_tail[:-1]

    # Check if cc is ever read (in conditions etc.).
    cc_read = any(
        re.search(r"\bcc\b", l) and not re.match(r"^\s*cc\.[xy]\s*=", l)
        for l in run_body + main_tail_body
    )
    cleaned_body = []
    hazards = set()
    for line in run_body + main_tail_body:
        raw = line.rstrip("\r\n")
        if not cc_read and re.match(r"^\s*cc\.[xy]\s*=", raw):
            continue
        if keep_varyings is not None:
            m_var = re.match(r"^\s*(v_\w+)\s*=", raw)
            if m_var and m_var.group(1) not in keep_varyings:
                continue
        raw = _unwrap_vec4_scalar(raw)
        raw = _rewrite_pica_mul_line(raw, hazards, keep_mul)
        cleaned_body.append(raw + "\n")

    body_text = "".join(cleaned_body)
    uses_pica_mul = "picaMul(" in body_text
    uses_mul_lane = uses_pica_mul or ("mulLane(" in body_text)

    # Separate global declarations, helpers, and temp declarations.
    kept_header = []
    local_decls = []
    in_mul_helper = False
    for line in header_lines:
        s = line.strip()
        if s.startswith("float mulLane(") or s.startswith("vec4 picaMul("):
            in_mul_helper = (
                (s.startswith("float mulLane(") and not uses_mul_lane)
                or (s.startswith("vec4 picaMul(") and not uses_pica_mul)
            )
            if in_mul_helper:
                continue
        if in_mul_helper:
            if s == "}":
                in_mul_helper = False
            continue
        m_temp = re.fullmatch(
            r"(vec4 (?:r|o)\d+|ivec2 a0|int aL|bvec2 cc) = [^;]+;", s
        )
        if m_temp:
            var_name = m_temp.group(1).split()[1]
            if re.search(rf"\b{var_name}\b", body_text):
                local_decls.append(f"  {s}\n")
            continue
        m_attr = re.fullmatch(r"attribute vec4 (v\d+);", s)
        if m_attr:
            if not re.search(rf"\b{m_attr.group(1)}\b", body_text):
                continue
        m_vary = re.fullmatch(r"varying \w+ (v_\w+);", s)
        if m_vary and keep_varyings is not None:
            if m_vary.group(1) not in keep_varyings:
                continue
        kept_header.append(line)

    return "".join(
        kept_header + ["void main() {\n"] + local_decls + cleaned_body + ["}\n"]
    )


def strip_fs_varyings(fs, keep_varyings):
    """Drop unused varying declarations from a fragment shader."""
    lines = fs.splitlines(keepends=True)
    body_idx = next(
        i for i, l in enumerate(lines) if l.startswith("void main()")
    )
    body = "".join(lines[body_idx:])
    out = []
    for line in lines[:body_idx]:
        m = re.fullmatch(r"varying \w+ (v_\w+);", line.strip())
        if m and m.group(1) not in keep_varyings:
            if re.search(rf"\b{m.group(1)}\b", body):
                raise ValueError(f"Fragment shader uses {m.group(1)}")
            continue
        out.append(line)
    return "".join(out) + body


def synthetic_cached_one():
    """Single cached indirect load used twice in gl_Position."""
    return "\n".join([
        "attribute vec4 v0;",
        "uniform vec4 u[96];",
        "void main() {",
        "  vec4 row = u[int(v0.x)];",
        "  vec4 s = v0 * row + row.wzyx;",
        "  gl_Position = s;",
        "}",
        "",
    ])


def synthetic_fn_one():
    """Pass u[int(v0.x)] directly to a helper function with no local row."""
    return "\n".join([
        "attribute vec4 v0;",
        "uniform vec4 u[96];",
        "vec4 f(vec4 row) {",
        "  return v0 * row + row.wzyx;",
        "}",
        "void main() {",
        "  gl_Position = f(u[int(v0.x)]);",
        "}",
        "",
    ])


def synthetic_1row_9():
    """9 dynamic reads through one reused vec4 row variable."""
    lines = [
        "attribute vec4 v0;",
        "uniform vec4 u[96];",
        "void main() {",
        "  vec4 a = v0;",
        "  vec4 b = v0.wzyx;",
        "  vec4 row;",
    ]
    for i in range(9):
        lines.append(f"  row = u[int(v0.x) + {i}];")
        lines.append("  a = a * 0.5 + row;")
        lines.append("  b = b * 0.5 + row.wzyx;")
    lines += ["  gl_Position = a + b;", "}", ""]
    return "\n".join(lines)


def synthetic_3row_9():
    """9 dynamic reads held in 3 simultaneously live vec4 variables per group."""
    lines = [
        "attribute vec4 v0;",
        "uniform vec4 u[96];",
        "void main() {",
        "  vec4 a = v0;",
        "  vec4 b = v0.wzyx;",
    ]
    for g in range(3):
        base = 3 * g
        lines += [
            f"  vec4 g{g}r0 = u[int(v0.x) + {base}];",
            f"  vec4 g{g}r1 = u[int(v0.x) + {base + 1}];",
            f"  vec4 g{g}r2 = u[int(v0.x) + {base + 2}];",
            f"  a = a + vec4(dot(g{g}r0, v0), dot(g{g}r1, v0), "
            f"dot(g{g}r2, v0), 1.0);",
            f"  b = b + vec4(dot(g{g}r0.xyz, v0.xyz), "
            f"dot(g{g}r1.xyz, v0.xyz), dot(g{g}r2.xyz, v0.xyz), 1.0);",
        ]
    lines += ["  gl_Position = a + b;", "}", ""]
    return "\n".join(lines)


def syn_1row_9_varyings(keep_in_cs=False):
    """synthetic_1row_9 routing a to gl_Position and b to v_color."""
    base = synthetic_1row_9()
    base = base.replace(
        "uniform vec4 u[96];\n",
        "uniform vec4 u[96];\nvarying vec4 v_color;\n",
        1,
    )
    pos = "a + u[95].x * b" if keep_in_cs else "a"
    return base.replace(
        "  gl_Position = a + b;\n",
        f"  gl_Position = {pos};\n  v_color = b;\n",
        1,
    )


def syn_1row_9_static_u():
    """synthetic_1row_9 mixing static u[0] and u[93] with dynamic row."""
    base = synthetic_1row_9()
    return base.replace(
        "  a = a * 0.5 + row;\n  b = b * 0.5 + row.wzyx;\n",
        "  a = a * 0.5 + row + u[0];\n  b = b * 0.5 + row.wzyx + u[93];\n",
    )


def replace_a0y_with_a0x(vs):
    """Replace + a0.y with + a0.x on the 6 r4 bone-normal dot lines."""
    lines = vs.splitlines(keepends=True)
    out = []
    for line in lines:
        if "r4." in line and "+ a0.y]" in line:
            out.append(line.replace("+ a0.y]", "+ a0.x]"))
        else:
            out.append(line)
    return "".join(out)


def reuse_first_row(vs):
    """Reuse only bone 0 row 20 into local srow; keep other 5 rows inline."""
    lines = vs.splitlines(keepends=True)
    for i in range(len(lines)):
        m = _skin_block_match(lines, i)
        if m:
            indent, _lane, a0y_idx, _dot_end, _acc_end = m
            r3x = a0y_idx + 1
            r4x = a0y_idx + 4
            if "r3.x =" not in lines[r3x] or "r4.x =" not in lines[r4x]:
                raise ValueError("Expected raw r3.x and r4.x lines")
            lines[r3x : r3x + 1] = [
                f"{indent}vec4 srow = c[20 + a0.x];\n",
                f"{indent}r3.x = dot(srow, r15);\n",
                f"{indent}r4.x = dot(srow.xyz, r14.xyz);\n",
            ]
            del lines[r4x + 2]
            return "".join(lines)
    raise ValueError("No skin block found")


def srow_fanout1(vs):
    """Load each r3 bone row into srow without sharing it with r4."""
    lines = vs.splitlines(keepends=True)
    out = []
    for line in lines:
        m = re.match(
            r"^(\s*)r3\.([xyz]) = \(vec4\(dot\(\(c\[(\d+) \+ a0\.x\]\.xyzw\), "
            r"\(r15\.xyzw\)\)\)\)\.\2;$",
            line.rstrip("\r\n"),
        )
        if m:
            indent, comp, row = m.groups()
            out.append(f"{indent}srow = c[{row} + a0.x];\n")
            out.append(f"{indent}r3.{comp} = dot(srow, r15);\n")
        else:
            out.append(line)
    text = "".join(out)
    if "srow = " not in text:
        raise ValueError("No r3 skin lines found")
    return text.replace("void run() {\n", "void run() {\n  vec4 srow;\n", 1)


def keep_r11_in_cs(vs, zero_expr="c[93].x"):
    """Reference r11 in o0.x before gl_Position with zero numerical effect."""
    target = "  vec4 p = vec4("
    if target not in vs:
        raise ValueError("Expected vec4 p = vec4(")
    return vs.replace(
        target,
        f"  o0.x += {zero_expr} * (r11.x + r11.y + r11.z);\n{target}",
        1,
    )


def _remap_static_c(match, target_name="cs"):
    idx = int(match.group(1))
    if 0 <= idx <= 19:
        return f"{target_name}[{idx}]"
    if 80 <= idx <= 95:
        return f"{target_name}[{idx - 60}]"
    raise ValueError(f"Unexpected static uniform index c[{idx}]")


def split_cb_cs(vs):
    """Split c[96] into dynamic bone array cb[60] and static cs[36]."""
    if "uniform vec4 c[96];\n" not in vs:
        raise ValueError("Expected uniform vec4 c[96];")
    text = vs.replace(
        "uniform vec4 c[96];\n",
        "uniform vec4 cb[60];\nuniform vec4 cs[36];\n",
        1,
    )
    text = text.replace("c[20 + a0.x]", "cb[a0.x]")
    text = text.replace("c[21 + a0.x]", "cb[a0.x + 1]")
    text = text.replace("c[22 + a0.x]", "cb[a0.x + 2]")
    return re.sub(r"\bc\[(\d+)\]", lambda m: _remap_static_c(m, "cs"), text)


def use_idx_var(vs):
    """Hoist int idx = a0.x + 20; out of the srow index expressions."""
    if "  vec4 srow;\n" not in vs:
        raise ValueError("Expected vec4 srow;")
    text = vs.replace("  vec4 srow;\n", "  int idx = 0;\n  vec4 srow;\n", 1)
    text = re.sub(
        r"^(\s*)a0\.x = int\(\(r1\.xyyy\)\.x\);$",
        r"\1a0.x = int((r1.xyyy).x);\n\1idx = a0.x + 20;",
        text,
        flags=re.M,
    )
    text = text.replace("c[20 + a0.x]", "c[idx]")
    text = text.replace("c[21 + a0.x]", "c[idx + 1]")
    return text.replace("c[22 + a0.x]", "c[idx + 2]")


def use_scalar_ax(vs):
    """Replace ivec2 a0 with scalar int ax."""
    if "  ivec2 a0 = ivec2(0);\n" not in vs:
        raise ValueError("Expected ivec2 a0 = ivec2(0);")
    return vs.replace("  ivec2 a0 = ivec2(0);\n", "  int ax = 0;\n", 1).replace(
        "a0.x", "ax"
    )


def vec4_dot_only(vs):
    """Avoid srow.xyz sub-swizzle by promoting r14.xyz to vec4(..., 0.0)."""
    if "dot(srow.xyz, r14.xyz)" not in vs:
        raise ValueError("Expected dot(srow.xyz, r14.xyz)")
    return vs.replace(
        "dot(srow.xyz, r14.xyz)", "dot(srow, vec4(r14.xyz, 0.0))"
    )


def split_vec3_norm_vs(vs):
    """Split c[96] into vec4 cb[45], vec3 cn[45], and static vec4 cs[36]."""
    cleaned = clean_vs(inline_direct_skin(vs))
    text = cleaned.replace(
        "uniform vec4 c[96];\n",
        "uniform vec4 cb[45];\nuniform vec3 cn[45];\nuniform vec4 cs[36];\n",
        1,
    )
    for off, add in ((20, ""), (21, " + 1"), (22, " + 2")):
        text = text.replace(f"c[{off} + a0.x]", f"cb[a0.x{add}]")
        text = text.replace(f"c[{off} + a0.y].xyz", f"cn[a0.y{add}]")
    return re.sub(r"\bc\[(\d+)\]", lambda m: _remap_static_c(m, "cs"), text)


def for_skin_vs(vs, bones=3, use_srow=False, dyn_break=False):
    """Replace skin blocks with a GLSL ES 1.00 for loop."""
    lines = vs.splitlines(keepends=True)
    matches = []
    i = 0
    while i < len(lines):
        m = _skin_block_match(lines, i)
        if m:
            matches.append((i, *m))
            i = m[4]
        else:
            i += 1
    if len(matches) < 2:
        raise ValueError("Expected at least 2 skin blocks")
    for k in range(len(matches) - 1):
        for between in lines[matches[k][5] : matches[k + 1][0]]:
            s = between.strip()
            if s and not s.startswith(("r0.xy =", "cc.x =", "cc.y =")):
                raise ValueError(f"Unexpected code between bones: {s}")
    indent = matches[0][1]
    if bones == 3:
        bidx = "b == 0 ? v6.x : (b == 1 ? v6.y : v6.z)"
        bw = "b == 0 ? v7.x : (b == 1 ? v7.y : v7.z)"
    elif bones == 4:
        bidx = "b == 0 ? v6.x : (b == 1 ? v6.y : (b == 2 ? v6.z : v6.w))"
        bw = "b == 0 ? v7.x : (b == 1 ? v7.y : (b == 2 ? v7.z : v7.w))"
    else:
        raise ValueError(f"Unsupported bone count {bones}")
    loop = [f"{indent}for (int b = 0; b < {bones}; ++b) {{\n"]
    if dyn_break:
        loop.append(f"{indent}  if (float(b) > c[93].y + 10.0) break;\n")
    loop += [
        f"{indent}  float bidx = {bidx};\n",
        f"{indent}  float bw = {bw};\n",
        f"{indent}  r1.xy = (c[93].wwww * vec4(bidx)).xy;\n",
        f"{indent}  r1.w = (c[94].wwww * vec4(bw)).w;\n",
        f"{indent}  a0.x = int((r1.xyyy).x);\n",
    ]
    if use_srow:
        loop.append(f"{indent}  vec4 srow;\n")
        for row, comp in zip((20, 21, 22), "xyz"):
            loop += [
                f"{indent}  srow = c[{row} + a0.x];\n",
                f"{indent}  r8.{comp} += r1.w * dot(srow, r15);\n",
                f"{indent}  r11.{comp} += r1.w * dot(srow.xyz, r14.xyz);\n",
            ]
    else:
        loop.append(f"{indent}  a0.y = int((r1.xyyy).y);\n")
        for row, comp in zip((20, 21, 22), "xyz"):
            loop.append(
                f"{indent}  r8.{comp} += r1.w * dot(c[{row} + a0.x], r15);\n"
            )
        for row, comp in zip((20, 21, 22), "xyz"):
            loop.append(
                f"{indent}  r11.{comp} += r1.w * "
                f"dot(c[{row} + a0.y].xyz, r14.xyz);\n"
            )
    loop.append(f"{indent}}}\n")
    lines[matches[0][0] : matches[-1][5]] = loop
    return clean_vs("".join(lines))


def drop_last_bone_normal(vs):
    """Keep 9 position reads + 6 normal reads (15 inline, zero reuse)."""
    cleaned = clean_vs(inline_direct_skin(vs))
    lines = cleaned.splitlines(keepends=True)
    norm_idxs = [
        i
        for i, l in enumerate(lines)
        if "r11." in l and "+ a0.y].xyz" in l
    ]
    if len(norm_idxs) < 3:
        raise ValueError("Expected at least 3 normal bone lines")
    for idx in reversed(norm_idxs[-3:]):
        del lines[idx]
    return "".join(lines)


def _read_pair(root, key):
    return (
        (root / f"{key}.vert").read_text(),
        (root / f"{key}.frag").read_text(),
    )


def build_cases(full049, full0410, check38):
    """Build ordered DrawCase list from synthetic and captured shaders."""
    p13_orig_vs, p13_orig_fs = _read_pair(full049, "d6eb3fe8041ca098")
    p13_ctrl_vs, p13_ctrl_fs = _read_pair(full0410, "d6eb3fe8041ca098")
    p14_raw_vs, p14_raw_fs = _read_pair(full049, "5433c9eb2daf5173")
    p14_ctrl_vs, p14_ctrl_fs = _read_pair(check38, "5433c9eb2daf5173")
    p33_raw_vs, _ = _read_pair(full049, "5ebf4c520123a398")
    _, p33_fs = _read_pair(check38, "5ebf4c520123a398")
    p44_vs, p44_fs = _read_pair(check38, "5f176f87e74544f9")
    p55_vs, p55_fs = _read_pair(check38, "5f6caf0283e97be9")
    p15_vs, p15_fs = _read_pair(check38, "9d471ce70587c3b5")
    p42_vs, p42_fs = _read_pair(check38, "470a77aafa6dbb98")
    p45_vs, p45_fs = _read_pair(check38, "4e4a862b67e939d6")
    p07_vs, p07_fs = _read_pair(check38, "d5488a2e85277ea2")
    p19_vs, p19_fs = _read_pair(check38, "1f82e794dc5fd12d")
    p31_vs, p31_fs = _read_pair(check38, "bbd650ce14158b0c")
    p47_vs, p47_fs = _read_pair(check38, "4dfcccf2a852fd61")

    return [
        # Group A: synthetic controls
        ("syn", "syn_dyn_6", 6, synthetic("attribute", 6), FRAG_SOLID),
        ("syn", "syn_dyn_9", 6, synthetic("attribute", 9), FRAG_SOLID),
        ("syn", "syn_dyn_12", 6, synthetic("attribute", 12), FRAG_SOLID),
        ("syn", "syn_dyn_15", 6, synthetic("attribute", 15), FRAG_SOLID),
        ("syn", "syn_cached_1", 6, synthetic_cached_one(), FRAG_SOLID),
        ("syn", "syn_fn_1", 6, synthetic_fn_one(), FRAG_SOLID),
        ("syn", "syn_1row_9", 6, synthetic_1row_9(), FRAG_SOLID),
        ("syn", "syn_3row_9", 6, synthetic_3row_9(), FRAG_SOLID),
        # Group B: known-good P13 and cleanest P13/P14 candidates
        ("cand", "p13_orig", 201, p13_orig_vs, p13_orig_fs),
        ("cand", "p13_clean", 201, clean_vs(direct_skin(p13_orig_vs)), p13_orig_fs),
        (
            "cand",
            "p14_clean_varyings",
            390,
            clean_vs(direct_skin(p14_raw_vs), keep_varyings=KEEP_VARYINGS_2),
            strip_fs_varyings(p14_raw_fs, KEEP_VARYINGS_2),
        ),
        ("cand", "p14_clean", 390, clean_vs(direct_skin(p14_raw_vs)), p14_raw_fs),
        (
            "cand",
            "p14_clean_mul",
            390,
            clean_vs(direct_skin(p14_raw_vs), keep_mul=True),
            p14_raw_fs,
        ),
        (
            "cand",
            "p14_helper",
            390,
            clean_vs(helper_skin(p14_raw_vs)),
            p14_raw_fs,
        ),
        (
            "cand",
            "p14_4bone_clean",
            390,
            clean_vs(direct_skin(add_fourth_bone(p14_raw_vs))),
            p14_raw_fs,
        ),
        # Group C: other unique check38 shaders
        ("check38", "p33_clean", 198, clean_vs(direct_skin(p33_raw_vs)), p33_fs),
        ("check38", "p44_clean", 198, clean_vs(direct_skin(p44_vs)), p44_fs),
        ("check38", "p55_clean", 198, clean_vs(direct_skin(p55_vs)), p55_fs),
        ("check38", "p15_orig", 198, p15_vs, p15_fs),
        ("check38", "p42_orig", 198, p42_vs, p42_fs),
        ("check38", "p45_orig", 198, p45_vs, p45_fs),
        ("check38", "p45_clean", 198, clean_vs(p45_vs), p45_fs),
        ("check38", "p07_orig", 198, p07_vs, p07_fs),
        ("check38", "p19_orig", 198, p19_vs, p19_fs),
        ("check38", "p31_orig", 198, p31_vs, p31_fs),
        ("check38", "p47_orig", 198, p47_vs, p47_fs),
        # Group D: intermediate isolation steps on P13 & P14
        ("iso", "p13_direct", 201, direct_skin(p13_orig_vs), p13_orig_fs),
        ("iso", "p13_interleave", 201, interleave_skin(p13_orig_vs), p13_orig_fs),
        ("iso", "p14_direct", 390, direct_skin(p14_raw_vs), p14_raw_fs),
        ("iso", "p14_interleave", 390, interleave_skin(p14_raw_vs), p14_raw_fs),
        # Group E: known-failing negative controls last
        ("ctrl", "p13_check37_ctrl", 201, p13_ctrl_vs, p13_ctrl_fs),
        ("ctrl", "p14_check40_ctrl", 390, p14_ctrl_vs, p14_ctrl_fs),
    ]


def build_draw2_cases(full049, _full0410, _check38):
    """Build 26-case bisection and candidate DrawCase list for GPU-Draw 2."""
    p13_orig_vs, p13_orig_fs = _read_pair(full049, "d6eb3fe8041ca098")
    p14_raw_vs, p14_raw_fs = _read_pair(full049, "5433c9eb2daf5173")
    p13_clean_vs = clean_vs(direct_skin(p13_orig_vs))
    p14_clean_vs = clean_vs(direct_skin(p14_raw_vs))
    p14_split_vs = split_cb_cs(p14_clean_vs)

    return [
        # Group A: bisection of p13_orig -> p13_clean and synthetic reproducers
        ("bisect", "b01_p13_clean_orig", 201, clean_vs(p13_orig_vs), p13_orig_fs),
        (
            "bisect",
            "b02_p13_a0x_only",
            201,
            replace_a0y_with_a0x(p13_orig_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b03_p13_reuse_1row",
            201,
            reuse_first_row(p13_orig_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b04_p13_reuse_1bone",
            201,
            interleave_skin(p13_orig_vs, max_blocks=1),
            p13_orig_fs,
        ),
        ("bisect", "b05_p13_no_fs_varyings", 201, p13_clean_vs, FRAG_SOLID),
        (
            "bisect",
            "b06_p13_keep_r11_in_cs",
            201,
            keep_r11_in_cs(p13_clean_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b07_p13_split_cb_cs",
            201,
            split_cb_cs(p13_clean_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b08_p13_idx_var",
            201,
            use_idx_var(p13_clean_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b09_p13_scalar_int",
            201,
            use_scalar_ax(p13_clean_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b10_p13_vec4_dot_only",
            201,
            vec4_dot_only(p13_clean_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b11_p13_srow_fanout1",
            201,
            srow_fanout1(p13_orig_vs),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b12_syn_with_varyings",
            6,
            syn_1row_9_varyings(keep_in_cs=False),
            FRAG_VARYING,
        ),
        (
            "bisect",
            "b13_syn_with_static_u",
            6,
            syn_1row_9_static_u(),
            FRAG_SOLID,
        ),
        (
            "bisect",
            "b14_p13_direct_inline",
            201,
            clean_vs(inline_direct_skin(p13_orig_vs)),
            p13_orig_fs,
        ),
        (
            "bisect",
            "b15_syn_varyings_keep",
            6,
            syn_1row_9_varyings(keep_in_cs=True),
            FRAG_VARYING,
        ),
        # Group B: exact candidate solutions for P14 and 4-bone skinning
        (
            "sol",
            "s01_p14_keep_r11_in_cs",
            390,
            keep_r11_in_cs(p14_clean_vs),
            p14_raw_fs,
        ),
        ("sol", "s02_p14_split_cb_cs", 390, p14_split_vs, p14_raw_fs),
        (
            "sol",
            "s03_p14_split_keep_r11",
            390,
            keep_r11_in_cs(p14_split_vs, zero_expr="cs[33].x"),
            p14_raw_fs,
        ),
        (
            "sol",
            "s04_p14_vec4_dot_only",
            390,
            vec4_dot_only(p14_clean_vs),
            p14_raw_fs,
        ),
        (
            "sol",
            "s05_p14_int_idx",
            390,
            use_idx_var(use_scalar_ax(p14_clean_vs)),
            p14_raw_fs,
        ),
        (
            "sol",
            "s06_p14_vec3_norm",
            390,
            split_vec3_norm_vs(p14_raw_vs),
            p14_raw_fs,
        ),
        (
            "sol",
            "s07_p14_for_inline",
            390,
            for_skin_vs(p14_raw_vs, bones=3, use_srow=False, dyn_break=False),
            p14_raw_fs,
        ),
        (
            "sol",
            "s08_p14_for_srow",
            390,
            for_skin_vs(p14_raw_vs, bones=3, use_srow=True, dyn_break=False),
            p14_raw_fs,
        ),
        (
            "sol",
            "s09_p14_for_dyn_break",
            390,
            for_skin_vs(p14_raw_vs, bones=3, use_srow=False, dyn_break=True),
            p14_raw_fs,
        ),
        (
            "sol",
            "s10_p14_4bone_for_dyn",
            390,
            for_skin_vs(p14_raw_vs, bones=4, use_srow=False, dyn_break=True),
            p14_raw_fs,
        ),
        (
            "sol",
            "s11_p14_15inline_ctrl",
            390,
            drop_last_bone_normal(p14_raw_vs),
            p14_raw_fs,
        ),
    ]


def generate(output, full049, full0410, check38, suite="draw1"):
    """Write private GPU-Draw project under ~/Developer/oot3d-local."""
    private = Path.home() / "Developer/oot3d-local"
    if not output.resolve().is_relative_to(private.resolve()):
        raise ValueError("Use private storage")
    builder = build_draw2_cases if suite == "draw2" else build_cases
    rows = []
    header = ["static const DrawCase cases[] = {"]
    pairs = output / "pairs"
    pairs.mkdir(parents=True, exist_ok=False)
    for idx, (group, name, indices, vs, fs) in enumerate(
        builder(full049, full0410, check38), 1
    ):
        digest = hashlib.sha256((vs + "\0" + fs).encode()).hexdigest()
        rows.append(
            dict(id=idx, group=group, name=name, indices=indices, sha256=digest)
        )
        (pairs / f"{idx}.vert").write_text(vs)
        (pairs / f"{idx}.frag").write_text(fs)
        header.append(
            f"{{{idx},{indices},{json.dumps(name)},"
            f"{json.dumps(vs)},{json.dumps(fs)}}},"
        )
    data = json.dumps(rows, indent=2).encode()
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    (output / "manifest.json").write_bytes(data)
    header += ["};", f"constexpr int kDrawId = {tag};"]
    src = Path(__file__).resolve().parents[1] / "gpucheck"
    for fname in (
        "main.cpp",
        "draw.inc",
        "icon.svg",
        "CMakePresets.json",
        "sdk-location.json",
        "symbian-project.json",
    ):
        shutil.copyfile(src / fname, output / fname)
    cmake = (src / "CMakeLists.txt").read_text()
    (output / "CMakeLists.txt").write_text(
        cmake + "\ntarget_compile_definitions(ootgpu PRIVATE OOT_GPU_DRAW=1)\n"
    )
    config = (src / "symbian.toml").read_text()
    ver = "0, 6, 0" if suite == "draw2" else "0, 5, 0"
    cap = "GPU Draw 2" if suite == "draw2" else "GPU Draw"
    (output / "symbian.toml").write_text(
        config.replace("0, 1, 0", ver).replace(
            'caption = "ootgpu"', f'caption = "{cap}"'
        )
    )
    (output / "cases.h").write_text("\n".join(header) + "\n")
    print(len(rows), tag)


def parse_log(data, log, simulator=False):
    """Validate GPU-Draw log completeness and return per-case records."""
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    renderer = "POWERVR EKA2L1" if simulator else "VideoCore IV HW"
    lines = log.splitlines()
    for marker in (f"draw_id {tag}", f"{renderer} 7937", "PASS 0"):
        if marker not in lines:
            raise ValueError(f"Missing {marker}")
    rows = json.loads(data)
    by_id = {row["id"]: row for row in rows}
    expected_ids = [row["id"] for row in rows]
    metrics = []
    cur = None
    total_seen = None
    failures_seen = None
    complete_seen = None

    for line in lines:
        parts = line.split()
        if len(parts) != 2:
            continue
        key, raw_val = parts
        try:
            val = int(raw_val)
        except ValueError:
            continue
        if key == "total":
            total_seen = val
        elif key == "case":
            if cur is not None:
                raise ValueError(f"Incomplete case {cur['id']}")
            if val not in by_id:
                raise ValueError(f"Unexpected case {val}")
            cur = {"id": val, "reset": False}
        elif key in ("result", "gl_err", "link_us", "draw_us"):
            if cur is None:
                raise ValueError(f"Metric {key} outside case")
            cur[key] = val
            if all(k in cur for k in ("result", "gl_err", "link_us", "draw_us")):
                metrics.append(cur)
        elif key == "reset_ctx":
            if not metrics or metrics[-1]["id"] != val:
                raise ValueError(f"Unexpected reset_ctx {val}")
            metrics[-1]["reset"] = True
        elif key == "reset_status" and val != 0:
            raise ValueError(f"Context reset failed: {val}")
        elif key == "failures":
            failures_seen = val
        elif key == "complete":
            complete_seen = val
        if cur is not None and metrics and metrics[-1] is cur:
            cur = None

    if cur is not None:
        raise ValueError(f"Incomplete trailing case {cur['id']}")
    if total_seen != len(rows) or complete_seen != len(rows):
        raise ValueError("Case count mismatch")
    if [m["id"] for m in metrics] != expected_ids:
        raise ValueError("Case sequence mismatch")
    expected_failures = sum(bool(m["result"]) for m in metrics)
    if failures_seen != expected_failures:
        raise ValueError("Failure count mismatch")
    for m in metrics:
        m["name"] = by_id[m["id"]]["name"]
        m["group"] = by_id[m["id"]]["group"]
    return renderer, metrics


def report(data, log, simulator=False):
    """Print parsed GPU-Draw results table."""
    renderer, metrics = parse_log(data, log, simulator)
    print(f"{renderer} {len(metrics)} cases")
    print(
        f"{'id':>2} {'group':<7} {'name':<20} {'res':<5} {'err':>5} "
        f"{'link_us':>8} {'draw_us':>8} {'rst':>3}"
    )
    for m in metrics:
        stage = STAGES[m["result"]] if m["result"] < len(STAGES) else str(m["result"])
        rst = "yes" if m["reset"] else "-"
        print(
            f"{m['id']:>2} {m['group']:<7} {m['name']:<20} {stage:<5} "
            f"{m['gl_err']:>5} {m['link_us']:>8} {m['draw_us']:>8} {rst:>3}"
        )
    passed = sum(m["result"] == 0 for m in metrics)
    print(f"{passed}/{len(metrics)} passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--generate", action="store_true")
    mode.add_argument("--report", type=Path, metavar="LOG")
    parser.add_argument("--full049", type=Path)
    parser.add_argument("--full0410", type=Path)
    parser.add_argument("--check38", type=Path)
    parser.add_argument("--suite", choices=("draw1", "draw2"), default="draw1")
    parser.add_argument("--simulator", action="store_true")
    args = parser.parse_args()
    if args.generate:
        if not (args.full049 and args.full0410 and args.check38):
            parser.error("--generate requires --full049, --full0410, --check38")
        generate(
            args.project, args.full049, args.full0410, args.check38, args.suite
        )
    else:
        report(
            (args.project / "manifest.json").read_bytes(),
            args.report.read_text(errors="replace"),
            args.simulator,
        )


if __name__ == "__main__":
    raise SystemExit(main())
