import hashlib
import json

import pytest

from gpu_draw import (
    KEEP_VARYINGS_2,
    add_fourth_bone,
    clean_vs,
    direct_skin,
    drop_last_bone_normal,
    for_skin_vs,
    helper_skin,
    inline_direct_skin,
    interleave_skin,
    keep_r11_in_cs,
    parse_log,
    replace_a0y_with_a0x,
    report,
    reuse_first_row,
    split_cb_cs,
    split_vec3_norm_vs,
    srow_fanout1,
    strip_fs_varyings,
    syn_1row_9_static_u,
    syn_1row_9_varyings,
    synthetic_1row_9,
    synthetic_3row_9,
    synthetic_cached_one,
    synthetic_fn_one,
    use_idx_var,
    use_scalar_ax,
    vec4_dot_only,
)


def _mini_vs(reused=False, with_branch=False):
    lines = [
        "uniform vec4 c[96];",
        "uniform vec2 u_depth;",
        "attribute vec4 v0;",
        "attribute vec4 v1;",
        "attribute vec4 v2;",
        "attribute vec4 v6;",
        "attribute vec4 v7;",
        "varying vec4 v_color;",
        "varying vec4 v_tc0;",
        "varying vec3 v_view;",
        "vec4 r0 = vec4(0.0);",
        "vec4 o0 = vec4(0.0);",
        "vec4 r1 = vec4(0.0);",
        "vec4 o1 = vec4(0.0);",
        "vec4 r3 = vec4(0.0);",
        "vec4 r4 = vec4(0.0);",
        "vec4 r5 = vec4(0.0);",
        "vec4 r8 = vec4(0.0);",
        "vec4 r11 = vec4(0.0);",
        "vec4 r14 = vec4(0.0);",
        "vec4 r15 = vec4(0.0);",
        "vec4 o2 = vec4(0.0);",
        "vec4 o6 = vec4(0.0);",
        "ivec2 a0 = ivec2(0);",
        "bvec2 cc = bvec2(false);",
        "float mulLane(float a, float b) {",
        "  return a == 0.0 || b == 0.0 ? 0.0 : a * b;",
        "}",
        "vec4 picaMul(vec4 a, vec4 b) {",
        "  return vec4(mulLane(a.x,b.x), mulLane(a.y,b.y),",
        "              mulLane(a.z,b.z), mulLane(a.w,b.w));",
        "}",
        "void run() {",
        "  cc.x = (c[93].xyyy).x == (r0.xyyy).x;",
        "  r8.xyzw = ((c[93].xxxx)).xyzw;",
        "  r11.xyzw = ((c[93].xxxx)).xyzw;",
        "  r15.xyzw = (picaMul((c[90].xxxx), (v0.xyzw))).xyzw;",
        "  r14.xyzw = (picaMul((c[90].yyyy), (v1.xyzw))).xyzw;",
    ]
    for lane in ("x", "z"):
        splat = lane * 4
        lines += [
            f"  r1.xy = (picaMul((c[93].wwww), (v6.{splat}))).xy;",
            f"  r1.w = (picaMul((c[94].wwww), (v7.{splat}))).w;",
            "  a0.x = int((r1.xyyy).x);",
            "  a0.y = int((r1.xyyy).y);",
        ]
        if reused:
            bname = "bone1row" if lane == "x" else "bone0row"
            lines += [
                f"  vec4 {bname}20 = c[20 + a0.x];",
                f"  vec4 {bname}21 = c[21 + a0.x];",
                f"  vec4 {bname}22 = c[22 + a0.x];",
                f"  r3.x = (vec4(dot(({bname}20.xyzw), (r15.xyzw)))).x;",
                f"  r3.y = (vec4(dot(({bname}21.xyzw), (r15.xyzw)))).y;",
                f"  r3.z = (vec4(dot(({bname}22.xyzw), (r15.xyzw)))).z;",
                f"  r4.x = (vec4(dot(({bname}20.xyzw).xyz, (r14.xyzw).xyz))).x;",
                f"  r4.y = (vec4(dot(({bname}21.xyzw).xyz, (r14.xyzw).xyz))).y;",
                f"  r4.z = (vec4(dot(({bname}22.xyzw).xyz, (r14.xyzw).xyz))).z;",
            ]
        else:
            lines += [
                "  r3.x = (vec4(dot((c[20 + a0.x].xyzw), (r15.xyzw)))).x;",
                "  r3.y = (vec4(dot((c[21 + a0.x].xyzw), (r15.xyzw)))).y;",
                "  r3.z = (vec4(dot((c[22 + a0.x].xyzw), (r15.xyzw)))).z;",
                "  r4.x = (vec4(dot((c[20 + a0.y].xyzw).xyz, (r14.xyzw).xyz))).x;",
                "  r4.y = (vec4(dot((c[21 + a0.y].xyzw).xyz, (r14.xyzw).xyz))).y;",
                "  r4.z = (vec4(dot((c[22 + a0.y].xyzw).xyz, (r14.xyzw).xyz))).z;",
            ]
        lines += [
            "  r8.xyzw = ((r1.wwww) * (r3.xyzw) + (r8.xyzw)).xyzw;",
            "  r11.xyzw = ((r1.wwww) * (r4.xyzw) + (r11.xyzw)).xyzw;",
        ]
    if with_branch:
        lines += ["  if (cc.x) {", "    r8.w = c[93].y;", "  }"]
    lines += [
        "  r0.w = (vec4(dot((r11.xyzw).xyz, (r11.xyzw).xyz))).w;",
        "  r0.w = (vec4(inversesqrt((r0.wwww).x))).w;",
        "  r11.xyzw = (picaMul((r11.xyzw), (r0.wwww))).xyzw;",
        "  o0.x = (vec4(dot((c[0].xyzw), (r8.xyzw)))).x;",
        "  o1.xyzw = r11.xyzw;",
        "  o2.xyzw = v0.xyzw;",
        "  o6.xyzw = r8.xyzw;",
        "  return;",
        "}",
        "void main() {",
        "  run();",
        "  gl_Position = vec4(o0.x, 0.0, 0.0, 1.0);",
        "  v_color = o1;",
        "  v_tc0 = o2;",
        "  v_view = o6.xyz;",
        "}",
        "",
    ]
    return "\n".join(lines)


def test_skin_transforms():
    for reused in (False, True):
        src = _mini_vs(reused=reused)
        inter = interleave_skin(src)
        assert "vec4 srow;" in inter
        assert "a0.y" not in inter
        assert "bone0row" not in inter
        assert inter.count("srow = c[") == 6
        assert "r3.x = dot(srow, r15);" in inter

        direct = direct_skin(src)
        assert "vec4 srow;" in direct
        assert "r3." not in direct
        assert "r4." not in direct
        assert "r8.x += r1.w * dot(srow, r15);" in direct
        assert "r11.z += r1.w * dot(srow.xyz, r14.xyz);" in direct

        helper = helper_skin(src)
        assert "void skinRow(" in helper
        assert helper.count("skinRow(c[") == 6
        assert "srow" not in helper

    four = add_fourth_bone(_mini_vs())
    assert four.count("a0.x = int") == 3
    assert "v6.wwww" in four and "v7.wwww" in four


def test_clean_vs_and_fs():
    cleaned = clean_vs(direct_skin(_mini_vs()))
    assert "void run()" not in cleaned
    assert "attribute vec4 v2;" not in cleaned
    assert "r5" not in cleaned
    assert "cc.x =" not in cleaned
    assert "  vec4 r8 = vec4(0.0);" in cleaned
    assert "  vec4 r3 = vec4(0.0);" not in cleaned
    assert "r0.w = inversesqrt((r0.wwww).x);" in cleaned
    assert "o0.x = dot((c[0].xyzw), (r8.xyzw));" in cleaned
    # Hazard picaMul for inversesqrt stays, non-hazard becomes normal multiply.
    assert "picaMul((r11.xyzw), (r0.wwww))" in cleaned
    assert "((c[90].xxxx) * (v0.xyzw)).xyzw" in cleaned

    kept_mul = clean_vs(direct_skin(_mini_vs()), keep_mul=True)
    assert "vec2(mulLane(" in kept_mul
    assert "r1.w = mulLane(" in kept_mul

    branched = clean_vs(_mini_vs(with_branch=True))
    assert "if (cc.x)" in branched
    assert "cc.x =" in branched

    two_var = clean_vs(direct_skin(_mini_vs()), keep_varyings=KEEP_VARYINGS_2)
    assert "v_view" not in two_var
    assert "v_color" in two_var and "v_tc0" in two_var

    no_hazard = _mini_vs().replace(
        "  r0.w = (vec4(inversesqrt((r0.wwww).x))).w;\n", ""
    )
    dropped_mul = clean_vs(direct_skin(no_hazard))
    assert "mulLane" not in dropped_mul
    assert "picaMul" not in dropped_mul

    helper_clean = clean_vs(helper_skin(_mini_vs()))
    assert "void skinRow(" in helper_clean
    assert "void run()" not in helper_clean

    fs = (
        "precision mediump float;\n"
        "varying vec4 v_color;\n"
        "varying vec4 v_tc0;\n"
        "varying vec3 v_view;\n"
        "void main() { gl_FragColor = v_color + v_tc0; }\n"
    )
    stripped = strip_fs_varyings(fs, KEEP_VARYINGS_2)
    assert "v_view" not in stripped
    assert "v_color" in stripped
    with pytest.raises(ValueError):
        strip_fs_varyings(fs, frozenset({"v_color"}))


def test_synthetic_helpers():
    assert "vec4 row = u[int(v0.x)];" in synthetic_cached_one()
    assert "vec4 f(vec4 row)" in synthetic_fn_one()
    assert synthetic_1row_9().count("row = u[int(v0.x)") == 9
    assert synthetic_3row_9().count("= u[int(v0.x)") == 9
    assert "varying vec4 v_color;" in syn_1row_9_varyings(keep_in_cs=False)
    assert "a + u[95].x * b;" in syn_1row_9_varyings(keep_in_cs=True)
    assert "+ u[93];" in syn_1row_9_static_u()


def test_draw2_transforms():
    src = _mini_vs().replace(
        "  gl_Position = vec4(o0.x, 0.0, 0.0, 1.0);",
        "  vec4 p = vec4(o0.x, 0.0, 0.0, 1.0);\n  gl_Position = p;",
    )
    a0x = replace_a0y_with_a0x(src)
    assert "r4." in a0x
    assert "+ a0.y]" not in a0x

    one_row = reuse_first_row(src)
    assert one_row.count("vec4 srow = c[20 + a0.x];") == 1
    assert one_row.count("dot(srow") == 2

    one_bone = interleave_skin(src, max_blocks=1)
    assert one_bone.count("srow = c[") == 3
    assert "+ a0.y]" in one_bone

    fan1 = srow_fanout1(src)
    assert fan1.count("srow = c[") == 6
    assert "+ a0.y]" in fan1

    inl = clean_vs(inline_direct_skin(src))
    assert "srow" not in inl
    assert inl.count("dot(c[2") == 12

    cleaned = clean_vs(direct_skin(src))
    kept = keep_r11_in_cs(cleaned)
    assert "o0.x += c[93].x * (r11.x + r11.y + r11.z);" in kept

    split = split_cb_cs(cleaned)
    assert "uniform vec4 cb[60];" in split
    assert "uniform vec4 cs[36];" in split
    assert "uniform vec4 c[96];" not in split
    assert "cb[a0.x + 2]" in split
    assert "cs[33]" in split

    idxv = use_idx_var(cleaned)
    assert "int idx = 0;" in idxv
    assert "idx = a0.x + 20;" in idxv
    assert "c[idx + 2]" in idxv

    ax = use_scalar_ax(cleaned)
    assert "int ax = 0;" in ax
    assert "a0.x" not in ax

    v4 = vec4_dot_only(cleaned)
    assert "dot(srow, vec4(r14.xyz, 0.0))" in v4

    v3 = split_vec3_norm_vs(src)
    assert "uniform vec4 cb[45];" in v3
    assert "uniform vec3 cn[45];" in v3
    assert "dot(cn[a0.y + 2], r14.xyz)" in v3

    f_inl = for_skin_vs(src, bones=3, use_srow=False, dyn_break=False)
    assert "for (int b = 0; b < 3; ++b)" in f_inl
    assert "break;" not in f_inl

    f_srow = for_skin_vs(src, bones=3, use_srow=True, dyn_break=False)
    assert "vec4 srow;" in f_srow

    f_dyn4 = for_skin_vs(src, bones=4, use_srow=False, dyn_break=True)
    assert "for (int b = 0; b < 4; ++b)" in f_dyn4
    assert "break;" in f_dyn4 and "v6.w" in f_dyn4

    dropped = drop_last_bone_normal(src)
    assert dropped.count("r11.") > 0
    assert dropped.count("+ a0.y].xyz") == 3


def test_report_parsing(capsys):
    rows = [
        dict(id=1, group="syn", name="a", indices=6, sha256="x"),
        dict(id=2, group="ctrl", name="b", indices=6, sha256="y"),
    ]
    data = json.dumps(rows).encode()
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    log = "\r\n".join([
        f"draw_id {tag}",
        "VideoCore IV HW 7937",
        "total 2",
        "case 1",
        "result 0",
        "gl_err 0",
        "link_us 100",
        "draw_us 200",
        "case 2",
        "result 5",
        "gl_err 1285",
        "link_us 300",
        "draw_us 400",
        "reset_ctx 2",
        "reset_status 0",
        "failures 1",
        "complete 2",
        "PASS 0",
        "",
    ])
    renderer, parsed = parse_log(data, log)
    assert renderer == "VideoCore IV HW"
    assert parsed[1]["reset"] is True
    assert parsed[1]["gl_err"] == 1285
    report(data, log)
    out = capsys.readouterr().out
    assert "1/2 passed" in out

    with pytest.raises(ValueError):
        parse_log(data, log, simulator=True)
    with pytest.raises(ValueError):
        parse_log(data, log.replace("PASS 0", ""))
    with pytest.raises(ValueError):
        parse_log(data, log.replace("complete 2", "complete 1"))
