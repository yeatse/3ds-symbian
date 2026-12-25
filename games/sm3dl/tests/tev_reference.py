"""Runs generated material shaders against a direct model of the combiner.

The model follows 3dbrew's description stage by stage. The shaders are plain
assignments, so a few substitutions make them Python.
"""

import re

import numpy as np

STAGES = (0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8)
ARITY = {0: 1, 1: 2, 2: 2, 3: 2, 4: 3, 5: 2, 8: 3, 9: 3}
ENABLE_LIGHT, LIGHT_CONFIG, LIGHT_0 = 0x8F, 0x1C3, 0x140


class Vec:
    """A GLSL vector with the swizzles the generator uses."""

    def __init__(self, *parts):
        self.v = np.concatenate([np.atleast_1d(p.v if isinstance(p, Vec) else p) for p in parts])

    def __getattr__(self, name):
        if name.startswith("__") or name == "v":
            raise AttributeError(name)
        index = [("rgba" if c in "rgba" else "xyzw").index(c) for c in name]
        return Vec(self.v[index]) if len(index) > 1 else float(self.v[index[0]])

    def _with(self, other, op):
        return Vec(op(self.v, other.v if isinstance(other, Vec) else other))

    def __add__(self, o): return self._with(o, lambda a, b: a + b)
    def __sub__(self, o): return self._with(o, lambda a, b: a - b)
    def __rsub__(self, o): return self._with(o, lambda a, b: b - a)
    def __mul__(self, o): return self._with(o, lambda a, b: a * b)
    def __neg__(self): return Vec(-self.v)
    __radd__, __rmul__ = __add__, __mul__


def _vector(size):
    def make(*parts):
        v = Vec(*parts)
        return Vec(np.repeat(v.v, size)) if len(v.v) == 1 else Vec(v.v[:size])
    return make


def _low(a, b):
    return a._with(b, np.minimum) if isinstance(a, Vec) else min(a, b)


def _high(a, b):
    return a._with(b, np.maximum) if isinstance(a, Vec) else max(a, b)


FUNCTIONS = {
    "vec2": _vector(2), "vec3": _vector(3), "vec4": _vector(4), "min": _low, "max": _high,
    "dot": lambda a, b: float(a.v @ b.v), "clamp": lambda x, a, b: _low(_high(x, a), b),
}


def run_shader(source, values):
    """Executes the assignments of `source` that define or read known names."""
    for line in source[source.index("void main()"):].splitlines():
        m = re.fullmatch(r"\s*(?:float |vec[234] )?(\w+) = (.*);", line)
        if m and not re.search(r"texture|fogged", m[2]):
            values[m[1]] = eval(m[2], FUNCTIONS, values)  # noqa: S307 - our own output


def combine(regs, values):
    """The combiner's output color and alpha, clamped as the framebuffer does."""
    zero = np.zeros(4)
    previous, buffer = zero, zero
    pending = values["u_buffer_color"].v
    light = regs[ENABLE_LIGHT] & 1
    config = regs[LIGHT_CONFIG]
    primary = np.append(values["lp"].v, values["la"] if config & 4 else 1.0) if light else zero
    secondary = np.append(values["ls"].v, values["la"] if config & 8 else 1.0) if light else zero
    for i, base in enumerate(STAGES):
        source, operand, op, _, scale = regs[base:base + 5]
        table = {0: values["cl"].v, 1: primary, 2: secondary, 3: values["tex0"].v,
                 4: values["tex1"].v, 5: values["tex2"].v, 13: buffer,
                 14: values["u_const"][i].v, 15: previous}

        def color(n):
            v, m = table[source >> 4 * n & 15], operand >> 4 * n & 15
            x = v[:3] if m < 2 else np.repeat(v[{1: 3, 2: 0, 4: 1, 6: 2}[m >> 1]], 3)
            return 1 - x if m & 1 else x

        def alpha(n):
            v, m = table[source >> (16 + 4 * n) & 15], operand >> (12 + 4 * n) & 7
            x = v[(3, 0, 1, 2)[m >> 1]]
            return 1 - x if m & 1 else x

        def apply(kind, x):
            result = {
                0: lambda: x(0), 1: lambda: x(0) * x(1), 2: lambda: x(0) + x(1),
                3: lambda: x(0) + x(1) - 0.5, 4: lambda: x(0) * x(2) + x(1) * (1 - x(2)),
                5: lambda: x(0) - x(1), 8: lambda: np.minimum(x(0) * x(1) + x(2), 1),
                9: lambda: np.minimum(x(0) + x(1), 1) * x(2),
            }[kind]()
            return np.clip(result, None, None)

        kind = op & 15
        if kind in (6, 7):
            d = np.clip(4 * np.dot(color(0) - 0.5, color(1) - 0.5), 0, 1)
            rgb = np.repeat(d, 3)
        else:
            rgb = apply(kind, color)
        a = d if kind == 7 else apply(op >> 16 & 15, alpha)
        rgb = np.clip(rgb * (1 << (scale & 3)), 0, 1)
        a = np.clip(a * (1 << (scale >> 16 & 3)), 0, 1)
        previous = np.append(rgb, a)
        buffer = pending
        if i < 4:
            update = regs[0xE0] >> 8
            pending = np.append(previous[:3] if update >> i & 1 else pending[:3],
                                previous[3] if update >> (4 + i) & 1 else pending[3])
    if regs[0xE0] & 7:
        fog = values["fg"]
        previous = np.append(previous[:3] * fog + values["u_fog_color"].v * (1 - fog), previous[3])
    return previous


def compare(directory, name, rng):
    """Largest difference over random inputs, or None if the model does not apply."""
    regs = [int(x) for x in (directory / f"{name}.regs").read_text().split()]
    fragment = (directory / f"{name}.frag").read_text()
    vertex = (directory / f"{name}.vert").read_text()
    if "u_lights" in fragment or regs[0xE0] & 7 == 7 or regs[0x104] & 0x71 == 1:
        return None  # general lighting, gas, never drawn
    worst = 0.0
    for _ in range(12):
        def unit(n):
            return Vec(rng.choice([0.0, 1.0, *rng.random(6)], n))
        values = {
            "u_const": [unit(4) for _ in range(6)], "u_buffer_color": unit(4), "cl": unit(4),
            "u_fog_color": unit(3), "tex0": unit(4), "tex1": unit(4), "tex2": unit(4),
            "ls": unit(3), "lp": unit(3), "la": float(rng.random()), "fg": float(rng.random()),
            "u_lamb": unit(3) + unit(3), "u_ldif": unit(3), "lb": Vec(rng.uniform(-1, 1, 3)),
            "u_alpha_ref": 0.5,
        }
        # The game's black constants and lights are part of the key.
        for i, base in enumerate(STAGES):
            if not regs[base + 3] & 0xFFFFFF:
                values["u_const"][i] = Vec(0, 0, 0, values["u_const"][i].a)
        if not regs[LIGHT_0] and not regs[LIGHT_0 + 1]:
            values["ls"] = Vec(0, 0, 0)
        if "fb = " in fragment:
            fb = max(values["tex2"].r * values["lb"].x + values["tex2"].g * values["lb"].y
                     + values["lb"].z, 0.0)
            values["lp"] = _low(values["u_lamb"] + values["u_ldif"] * fb, 1.0)
        for unit_bit in range(3):
            if not regs[0x80] >> unit_bit & 1:
                values[f"tex{unit_bit}"] = Vec(0, 0, 0, 0)
        uniforms = dict(values)
        expected = combine(regs, values)
        tail = "\n".join(line for line in vertex.splitlines()
                         if re.match(r"  (\w+ k\d+|m\d+) = ", line))
        run_shader("void main() {\n" + tail, values)
        run_shader(fragment, values)
        got = np.clip(values["gl_FragColor"].v, 0, 1)
        worst = max(worst, float(np.abs(got - expected).max()))
        if follows_vertices(regs):
            worst = max(worst, between_vertices(regs, uniforms, tail, fragment, unit))
    return worst


def follows_vertices(regs):
    """Whether alpha reads no color result, whose products are made per vertex."""
    for base in STAGES:
        if regs[base + 2] & 15 == 7:
            return False
        for n in range(ARITY[regs[base + 2] >> 16 & 15]):
            source = regs[base] >> (16 + 4 * n) & 15
            if source not in (0, 3, 4, 5, 14) and regs[base + 1] >> (12 + 4 * n) & 6:
                return False
    return True


def between_vertices(regs, uniforms, tail, fragment, unit):
    """Error of alpha halfway between two vertices with different colors."""
    ends = [{**uniforms, "cl": unit(4)} for _ in range(2)]
    middle = {**uniforms, "cl": (ends[0]["cl"] + ends[1]["cl"]) * 0.5}
    expected = combine(regs, middle)[3]
    for end in ends:
        run_shader("void main() {\n" + tail, end)
    for name in [n for n in ends[0] if re.fullmatch(r"m\d+", n)]:
        middle[name] = (ends[0][name] + ends[1][name]) * 0.5
    run_shader(fragment, middle)
    return abs(float(np.clip(middle["gl_FragColor"].v[3], 0, 1)) - expected)
