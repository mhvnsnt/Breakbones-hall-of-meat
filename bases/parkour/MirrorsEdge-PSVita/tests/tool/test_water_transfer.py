"""Check the water shader pairs and run their bindings against a recording GXM."""
import hashlib
from pathlib import Path
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gxp_cost import inspect


def sampler_units(data):
    # GXP parameter names are relative to the start of each 16-byte entry.
    count, offset = struct.unpack_from("<II", data, 36)
    units = {}
    for i in range(count):
        entry = 40 + offset + 16 * i
        name, category, index = struct.unpack_from("<iB7xI", data, entry)
        if category & 15 == 2:  # SCE_GXM_PARAMETER_CATEGORY_SAMPLER
            start = entry + name
            units[data[start:data.index(b"\0", start)].decode("ascii")] = index
    return units


def water_loop(source):
    bind = source.index("bool Renderer::bind_water(")
    begin = source.index("for (int i = int(displace);", bind)
    end = source.index("for (int i = int(displace)*2;", begin)
    return source[begin:end]


class WaterTransfer(unittest.TestCase):
    def test_water_programs(self):
        # Pin both halves of each pair verified with SceShaccCg 3.0.0 r13225.
        # read_text normalizes checkout line endings before hashing the Cg.
        masks = {"maskE": 0, "maskC": 1, "maskB": 2, "maskA": 3}
        for name, cg_sha, gxp_sha, primary, secondary, units in (
            ("tex_water_f",
             "63ffb01a7729577ab1bf6071771ae8384283e78310701b0964194c7bdc0e2353",
             "48b014f1dd1f99453b049ae58d01715231a44263b1d014f62a99543b60289845",
             49, 3, dict(masks, foam=4)),
            ("tex_water_distort_f",
             "932885248c078df9c7c307f13fedcf5ed07e842077ecea9806965ddd5adea43d",
             "db25d54e22e93f6c76ca6f4a124c2db435a0f0355e1b098e2daa2839e7a8bf40",
             33, 4, masks),
        ):
            with self.subTest(name=name):
                shader = ROOT / "shaders" / (name + ".gxp")
                source = shader.with_suffix(".cg").read_text(encoding="utf8")
                data = shader.read_bytes()
                self.assertEqual(hashlib.sha256(source.encode("utf8")).hexdigest(), cg_sha, "Cg")
                self.assertEqual(hashlib.sha256(data).hexdigest(), gxp_sha, "GXP")
                self.assertEqual(re.findall(r"uniform sampler2D (\w+)", source), list(units))
                self.assertEqual(sampler_units(data), units)
                cost = inspect(shader)
                self.assertEqual(cost["primary_instructions"], primary)
                self.assertEqual(cost["secondary_instructions"], secondary)
                self.assertEqual(cost["explicit_smp_instructions"], 0)
                self.assertEqual(cost["nondependent_texture_reads"], len(units))

    def test_linear_field_and_other_textures(self):
        surfaces = (ROOT / "src/vita/render_surfaces.cpp").read_text(encoding="utf8")
        self.assertIn("sceGxmTextureInitLinear(&field,data,SCE_GXM_TEXTURE_FORMAT_U8U8_00GR,", surfaces)
        self.assertIn("sceGxmSetFragmentTexture(context_,d.field,&field)", surfaces)
        outside = surfaces.replace(water_loop(surfaces), "", 1)
        for token in ("sceGxmTextureSetGammaMode", "SCE_GXM_TEXTURE_GAMMA_BGR"):
            self.assertEqual(outside.count(token), 0, token)

        render = (ROOT / "src/vita/render.cpp").read_text(encoding="utf8")
        self.assertEqual(render.count("sceGxmTextureSetGammaMode"), 1)

    def test_local_descriptors(self):
        source = (ROOT / "src/vita/render_surfaces.cpp").read_text(encoding="utf8")
        render = (ROOT / "src/vita/render.cpp").read_text(encoding="utf8")
        transfer = render.split("bool Renderer::set_transfer(", 1)[1].split("\n}", 1)[0]
        self.assertIn('pass ? "tex_water_distort_f" : "tex_water_f"', source)
        self.assertIn('{"foam","maskE","maskC","maskB","maskA"}', source)
        self.assertIn("for (int i = pass; i < 5; ++i)", source)
        self.assertIn("p.unit[pass][i] = sceGxmProgramParameterGetResourceIndex(sampler)", source)
        program = r"""
#include <cstddef>
#include <cassert>
#include <cstdint>
using std::size_t;
struct SceGxmTexture { int id, gamma; };
struct Texture { SceGxmTexture gxm; bool srgb; } textures_[5];
struct Sheet { int image[5] = {4,3,2,1,1}; } sheet;
// Sheet slots 1..4 map to GXP units 0..3. Only colour binds foam (slot 0).
struct Programs { unsigned unit[2][5] = {{4,0,1,2,3},{99,0,1,2,3}}; } p;
constexpr int SCE_GXM_TEXTURE_GAMMA_BGR = 7;
int context_, calls;
int sceGxmTextureSetGammaMode(SceGxmTexture* t, int gamma) {
    for (auto& src : textures_) assert(t != &src.gxm);
    t->gamma = gamma;
    return 0;
}
bool set_transfer(""" + transfer + r"""
}
int sceGxmSetFragmentTexture(int, unsigned unit, const SceGxmTexture* t) {
    const unsigned slot = calls++;
    assert(unit == (slot ? slot - 1 : 4));
    assert(t->id == sheet.image[slot] && t->gamma == SCE_GXM_TEXTURE_GAMMA_BGR);
    return 0;
}
bool bind(bool displace) {
""" + water_loop(source) + r"""
    return true;
}
int main() {
    // Outside water, the storage flags alone select hardware or software decode.
    for (int flags=0; flags<256; ++flags) {
        Texture tex{};
        if (!set_transfer(tex, flags) || tex.srgb != ((flags & 5) == 1) ||
            tex.gxm.gamma != ((flags & 5) == 5 ? SCE_GXM_TEXTURE_GAMMA_BGR : 0)) return 1;
    }
    for (int i=0; i<5; ++i) textures_[i].gxm = {i,i};
    for (int pass=0; pass<2; ++pass) {
        calls = pass;
        assert(bind(pass) && calls == 5);
        for (int i=0; i<5; ++i)
            assert(textures_[i].gxm.id == i && textures_[i].gxm.gamma == i);
    }
}
"""
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "water.cpp"
            path.write_text(program, encoding="utf8")
            exe = path.with_suffix(".exe")
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2",
                            str(path), "-o", str(exe)], check=True)
            self.assertEqual(subprocess.run([str(exe)]).returncode, 0)


if __name__ == "__main__":
    unittest.main()
