import shutil

import pytest

from validate_shaders import main

pytestmark = pytest.mark.skipif(
    shutil.which("glslangValidator") is None, reason="glslang not installed"
)

GOOD_FRAG = """precision mediump float;
varying vec2 v_uv;
uniform sampler2D u_tex;
void main() { gl_FragColor = texture2D(u_tex, v_uv); }
"""


def test_accepts_es100_fragment(tmp_path):
    (tmp_path / "ok.frag").write_text(GOOD_FRAG)
    assert main([str(tmp_path)]) == 0


@pytest.mark.parametrize(
    "source",
    [
        "#define READ(i) texture2D(u_tex, v_uv)\n" + GOOD_FRAG,
        GOOD_FRAG.replace("mediump", "highp"),
        GOOD_FRAG.replace("texture2D(u_tex, v_uv)", "vec4(1) + 1"),
    ],
)
def test_rejects_forbidden_or_invalid(tmp_path, source):
    (tmp_path / "bad.frag").write_text(source)
    assert main([str(tmp_path)]) == 1


def test_rejects_empty_dump(tmp_path):
    assert main([str(tmp_path)]) == 1


def test_logged_shader_pairs(tmp_path):
    log = tmp_path / "emulator.log"
    args = ["--log", str(log), str(tmp_path)]
    key = "0123456789abcdef"
    (tmp_path / f"{key}.frag").write_text(GOOD_FRAG)
    line = f"SM3DL gpu program 0: key {key}\n"
    log.write_text(line)
    assert main(args) == 1
    (tmp_path / f"{key}.vert").write_text(
        "void main() { gl_Position = vec4(1.0); }"
    )
    assert main(args) == 0
    log.write_text("")
    assert main(args) == 1
    log.write_text(line.replace("program 0", "program 1"))
    assert main(args) == 1
    log.write_text(line)
    (tmp_path / "other").mkdir()
    (tmp_path / "other" / f"{key}.frag").write_text(GOOD_FRAG + "\n")
    assert main(args) == 1
