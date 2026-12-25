import shutil
import struct
import subprocess

import pytest

import scan_shaders
from gpu_limits import measure, problems, relative_reads

HEAD = """attribute vec4 v0;
uniform vec4 c[96];
varying vec4 o;
void main() {
  ivec2 a0 = ivec2(v0.xy);
  vec4 r0 = vec4(0.0);
  vec4 r1;
"""
TAIL = "  o = r0;\n  gl_Position = v0;\n}\n"


def shader(tmp_path, body):
    path = tmp_path / "s.vert"
    path.write_text(HEAD + body + TAIL)
    return path


def dots(n):
    return "".join(f"  r0.x += dot(c[{i} + a0.x], v0);\n" for i in range(n))


def sums(n):
    return "".join(f"  r0 += c[{i} + a0.x];\n" for i in range(n))


def shared(n):
    return "".join(f"  r1 = c[{i} + a0.x];\n  r0.x += dot(r1, v0);\n  r0.y += dot(r1.xyz, v0.xyz);\n"
                   for i in range(n))


@pytest.mark.parametrize(
    "body, good",
    [(dots(15), True), (dots(16), False), (sums(13), True), (sums(14), False),
     (shared(3), True), (shared(6), False), ("  r0 = c[93] + c[94];\n", True)],
)
def test_relative_reads(tmp_path, body, good):
    assert (not problems(shader(tmp_path, body), fast=True)) == good


def test_counts_are_split(tmp_path):
    source = shader(tmp_path, dots(4) + sums(2) + shared(1)).read_text()
    assert relative_reads(source) == (7, 3, 1)


@pytest.mark.skipif(
    not all(map(shutil.which, ("glslangValidator", "spirv-opt", "spirv-dis"))),
    reason="glslang or SPIRV-Tools not installed",
)
def test_values_alive(tmp_path):
    def live(n):
        text = "".join(f"  vec4 k{i} = fract(v0 * {1.37 + i * 0.731:.3f} + c[{i}]);\n"
                       for i in range(n))
        for order in (range(n), reversed(range(n))):
            text += "".join(f"  r0 = fract(r0 * k{i}.yzwx + k{i});\n" for i in order)
        return text

    few, many = (measure(shader(tmp_path, live(n)))[1] for n in (3, 12))
    assert few < 24 < many
    assert problems(shader(tmp_path, live(3))) == []
    assert "scalars alive" in problems(shader(tmp_path, live(14)))[0]


def binary():
    """A DVLB with one program: mov o0, v0; end."""
    code = struct.pack("<2I", 0x13 << 26, 0x22 << 26)
    swizzle = struct.pack("<2I", 0x36F, 0)
    program = struct.pack("<4s9I", b"DVLP", 0, 40, 2, 48, 1, 0, 0, 0, 0) + code + swizzle
    output = struct.pack("<4H", 0, 0, 15, 0)
    entry = struct.pack("<4s15I", b"DVLE", 0, 0, 2, 0, 0, 64, 0, 64, 0, 64, 1, 72, 0, 72, 0) + output
    return struct.pack("<4s2I", b"DVLB", 1, 12 + len(program)) + program + entry


def yaz0_stored(data):
    out = b"Yaz0" + struct.pack(">I", len(data)) + bytes(8)
    for i in range(0, len(data), 8):
        out += b"\xff" + data[i:i + 8]
    return out


def test_finds_binaries():
    data = binary()
    assert scan_shaders.binaries(b"\0" * 12 + data + b"tail DVLB" + bytes(64)) == [data]
    assert scan_shaders.binaries(yaz0_stored(data)) == [data]
    # A back reference: "ab" and 6 more bytes from 2 back.
    assert scan_shaders.yaz0(b"Yaz0" + struct.pack(">I", 8) + bytes(8) +
                             b"\xc0ab\x40\x01") == b"abababab"


@pytest.mark.skipif(shutil.which("c++") is None, reason="no compiler")
def test_scan(tmp_path, capsys):
    (tmp_path / "game.bin").write_bytes(binary())
    out = tmp_path / "out"
    assert scan_shaders.main(["--out", str(out), str(tmp_path / "game.bin")]) == 0
    assert "1 files, 1 shader binaries" in capsys.readouterr().out
    assert any("o0" in p.read_text() for p in out.glob("*.vert"))
