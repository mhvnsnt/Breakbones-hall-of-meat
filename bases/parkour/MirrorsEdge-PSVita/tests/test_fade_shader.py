"""The text of the shaders of the fade and of the death gives the FadeInEffect and the DeathMaterial of the PC.

The unit test me_fade_material_is_the_one_of_the_pc holds MeScreenFade::apply to the same formula. The shaders
have their own copy of it, which no host program runs, so their lines are evaluated here.
"""
import itertools
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SHADER = ROOT / "shaders" / "grade_w1_lut_fade_f.cg"
DEATH = ROOT / "shaders" / "grade_w1_lut_death_f.cg"
FLAT = ROOT / "shaders" / "grade_w1_lut_death_flat_f.cg"
REACH = 16777215 / 8500


class Vec(tuple):
    def __add__(self, o):
        return Vec(a + b for a, b in zip(self, o))

    def __sub__(self, o):
        return Vec(a - b for a, b in zip(self, o))

    def __mul__(self, k):
        return Vec(a * k for a in self)


def clamp(v):
    return min(1.0, max(0.0, v))


def shader(scene, color, amount):
    text = SHADER.read_text(encoding="utf-8")
    lines = text[text.index("float3 d ="):text.index("return c;")].strip().split(";")
    space = {"c": Vec(scene), "fade": Vec(color), "power": amount ** 1.5, "uFadeGain": 2.5 * amount,
             "saturate": clamp, "dot": lambda a, b: sum(x * y for x, y in zip(a, b))}
    for line in filter(None, map(str.strip, lines)):
        line = re.sub(r"^float3? ", "", line)
        for old, new in (("uFade.rgb", "fade"), ("uFade.a", "power"), ("c.rgb", "c")):
            line = line.replace(old, new)
        exec(line, space)
    return space["c"]


def material(scene, color, amount):
    """Node by node: a lerp keyed by the distance of the colours, then a lerp of a plain one by the power."""
    d = [c - s for c, s in zip(color, scene)]
    p, m = amount ** 1.5, clamp((1 - clamp(.577 * sum(x * x for x in d))) * 2.5 * amount)
    keyed, plain = ([s + x * k for s, x in zip(scene, d)] for k in (m, p))
    return [k + p * (q - k) for k, q in zip(keyed, plain)]


class FadeShader(unittest.TestCase):
    def test_same_colour_as_the_pc_material(self):
        steps = [i / 4 for i in range(5)]
        for color in ((1, 1, 1), (0, 0, 0), (.8, .1, .05)):
            for amount in (0, .1, .25, .5, .75, .9, 1):
                for scene in itertools.product(steps, repeat=3):
                    for got, want in zip(shader(scene, color, amount), material(scene, color, amount)):
                        self.assertAlmostEqual(got, want, places=9)

    def test_ends(self):
        self.assertEqual(shader((.2, .5, .9), (1, 1, 1), 0), (.2, .5, .9))
        for got in shader((.2, .5, .9), (1, 1, 1), 1):
            self.assertAlmostEqual(got, 1)


def decode(x):
    return max(x * 255 / 1023, (x * 510 - 64) / 1023, (x * 387 * 255 / 96 - 259) / 1023,
               (x - 1) * 508 * 255 / 63 / 1023 + 1)


def death_shader(encoded, uv, depth, amount, near=3.0, far=60000.0, path=DEATH):
    """The linear colour after the lines of the shader, one channel, with the uniforms of render.cpp."""
    text = path.read_text(encoding="utf-8")
    lines = text[text.index("half2 p ="):text.index("half3 u =")]
    lines = re.sub(r"//.*", "", lines)
    span = far / (far - near)
    x, y = uv[0] - .5, (uv[1] - .5) * 1.5
    space = {"c": encoded, "stored": span * (1 - near / depth), "saturate": clamp, "max": max, "min": min,
             "dot_pp": x * x + y * y, "dx": 1 - amount, "dy": 1 - amount * amount, "dz": amount * (1 - amount),
             "bx": span, "by": amount * span * near / REACH}
    for line in filter(None, (" ".join(part.split()) for part in lines.split(";"))):
        if line.startswith("half2 p"):
            continue
        for old, new in (("tex2D<float>(depth, uv)", "stored"), ("dot(p, p)", "dot_pp"), ("c.rgb", "c"),
                         ("uDeath.x", "dx"), ("uDeath.y", "dy"), ("uDeath.z", "dz"), ("uDepth.x", "bx"),
                         ("uDepth.y", "by")):
            line = line.replace(old, new)
        exec(re.sub(r"^(float|half)3? ", "", line), space)
    return decode(space["c"])


def death_material(scene, uv, depth, amount):
    """Node by node, export 54 of Startup_INT. PlayerAimingDistance keeps its 1: only another effect gets a value."""
    k = 16777215
    far = clamp(8500 * (1 - k / (abs(depth - (1 - amount)) + k)))
    dark = scene + (scene * (1 - amount) - scene) * (1 - far)
    r2 = (uv[0] - .5) ** 2 + (1.5 * (uv[1] - .5)) ** 2
    return dark * (1 + ((1 - r2) * (1 - amount) - 1) * amount)


class DeathShader(unittest.TestCase):
    def test_both_grade_with_the_same_lines(self):
        tail = [path.read_text(encoding="utf-8").split("// The storage transfer")[1] for path in (DEATH, FLAT)]
        self.assertEqual(*tail)

    def test_same_light_as_the_pc_material(self):
        for amount in (.01, .25, .5, .75, 1):
            for uv in ((.5, .5), (0, 0), (1, .5), (.3, .9)):
                for depth in (3.5, 80, 700, 1900, 2100, 50000):
                    for step in range(0, 21):
                        got = death_shader(step / 20, uv, depth, amount)
                        want = death_material(decode(step / 20), uv, depth, amount)
                        self.assertAlmostEqual(got, want, delta=6e-4)  # the 1 unit of the aiming distance

    def test_no_light_lost_without_the_effect(self):
        for step in range(0, 256):
            self.assertAlmostEqual(death_shader(step / 255, (0, 0), 80, 0), decode(step / 255), places=12)

    def test_the_flat_one_is_the_same_far_from_the_eye(self):
        for amount in (.25, .6, 1):
            for uv in ((.5, .5), (0, 0), (.3, .9)):
                for step in range(0, 21):
                    self.assertAlmostEqual(death_shader(step / 20, uv, 80, amount, path=FLAT),
                                           death_shader(step / 20, uv, 50000, amount), places=12)

    def test_black_at_the_end(self):
        self.assertAlmostEqual(death_shader(1, (.5, .5), 5000, 1), 0)


if __name__ == "__main__":
    unittest.main()
