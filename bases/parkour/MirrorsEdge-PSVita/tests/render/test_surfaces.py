"""Public checks. Run with python3 -B tests/render/test_surfaces.py."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gxp_cost import inspect


class SurfaceTests(unittest.TestCase):
    def test_state_transitions(self):
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "surfaces"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc",
                            "tests/render/surfaces.cpp", "-o", str(exe)], cwd=ROOT, check=True)
            subprocess.run([str(exe)], check=True)

    def test_reflection_programs(self):
        # Bytes, temporary registers, nondependent reads. The sky alone
        # depends on the projected eye. Vertex lighting has no atlas.
        limits = {
            "v": (632, 0, 0), "f": (776, 4, 2), "fresnel_f": (884, 5, 2),
            "srgb_f": (888, 5, 2), "srgb_fresnel_f": (996, 4, 2),
            "vc_f": (772, 7, 1), "vc_fresnel_f": (868, 0, 1),
        }
        for variant, (size, temps, reads) in limits.items():
            with self.subTest(variant=variant):
                path = ROOT / "shaders" / ("tex_reflection_" + variant + ".gxp")
                info = inspect(path)
                self.assertEqual(info["nondependent_texture_reads"], reads)
                self.assertEqual(info["explicit_smp_instructions"], int(variant != "v"))
                self.assertEqual(info["secondary_instructions"], 0)
                data = path.read_bytes()
                # SceGxmProgram flags and four-bit texture unit modes in
                # declaration order (tex, texSky, optional texLm).
                self.assertFalse(data[20] & 8, "discard disables opaque HSR")
                self.assertEqual(struct.unpack_from("<Q", data, 28)[0], (0, 0x21, 0x121)[reads])
                self.assertLessEqual(struct.unpack_from("<I", data, 52)[0], temps)
                self.assertLessEqual(info["bytes"], size)

    def test_distortion_math(self):
        # Compile the actual Cg expressions with small host vector and sampler
        # adapters. Only strip stage interfaces, position and mask evaluation.
        def body(name):
            shader = (ROOT / "shaders" / (name + ".cg")).read_text()
            return shader.split(" main(", 1)[1].split("{", 1)[1].rsplit("}", 1)[0]

        with tempfile.TemporaryDirectory() as work:
            source = (ROOT / "tests/render/distortion.cpp").read_text()
            for marker, code in (
                ("FIELD_UV", body("distort_add_v").split("wvp);", 1)[1]),
                ("ACCUMULATE", body("distort_add_f")),
                ("WATER", "float d =" + body("tex_water_distort_f").split("float d =", 1)[1]),
                ("RESOLVE", body("distort_apply_f")),
            ):
                source = source.replace("// " + marker, code)
            path = Path(work) / "distortion.cpp"
            path.write_text(source)
            exe = Path(work) / "distortion"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-ffp-contract=off",
                            str(path), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_distortion_path(self):
        renderer = (ROOT / "src/vita/render.cpp").read_text()
        surfaces = (ROOT / "src/vita/render_surfaces.cpp").read_text()
        for name, reads in (("distort_add_f", 1), ("tex_water_distort_f", 4),
                            ("particle_clear_f", 0), ("distort_apply_f", 1)):
            with self.subTest(name=name):
                path = ROOT / "shaders" / (name + ".gxp")
                info = inspect(path)
                self.assertFalse(path.read_bytes()[20] & 8, "fragment kill")
                self.assertEqual(info["nondependent_texture_reads"], reads)
                self.assertEqual(info["explicit_smp_instructions"], int(name == "distort_apply_f"))
        self.assertIn('load_program("particle_clear_f"', surfaces)
        self.assertIn('load_program("distort_add_v"', surfaces)
        self.assertIn('sceGxmSetFragmentProgram(context_,d.clear)', surfaces)
        for axis in "UV":
            self.assertIn(f"Set{axis}AddrMode(&p->texture,SCE_GXM_TEXTURE_ADDR_CLAMP)", surfaces)
            self.assertIn(f"Set{axis}AddrMode(&field,SCE_GXM_TEXTURE_ADDR_REPEAT)", surfaces)
        self.assertIn("sceGxmSetUniformDataF(vs,p.pan[i]", surfaces)
        self.assertIn("sceGxmSetUniformDataF(buffer,d.uv,0,4,effect.sample", surfaces)
        self.assertIn("if (fields || (water && water_bends))", renderer)
        self.assertIn("water_bends && material->surface->water", renderer)
        self.assertNotIn("create_distortion", renderer.split("const bool refract=")[1].split("if (consider) begin_world")[0])

    def test_shader_budget(self):
        # Compiled instruction words across both phases, and texture reads.
        # This is a static ceiling. A word count cannot predict a GPU time.
        limits = {
            "tex_move_lit_v": (13, 0), "tex_move_vc_v": (36, 0),
            "distort_add_v": (9, 0), "distort_add_f": (17, 1),
            "tex_water_distort_f": (37, 4), "distort_apply_f": (5, 2),
            "tex_mirror_f": (51, 3), "tex_reflection_v": (32, 0),
            "tex_reflection_f": (32, 3), "tex_reflection_fresnel_f": (41, 3),
            "tex_reflection_srgb_f": (40, 3), "tex_reflection_srgb_fresnel_f": (49, 3),
            "tex_reflection_vc_f": (39, 2), "tex_reflection_vc_fresnel_f": (47, 2),
        }
        for name, (words, reads) in limits.items():
            with self.subTest(program=name):
                info = inspect(ROOT / "shaders" / (name + ".gxp"))
                self.assertGreater(info["primary_instructions"], 0)
                self.assertLessEqual(info["primary_instructions"] + info["secondary_instructions"], words)
                self.assertLessEqual(info["total_texture_reads"], reads)


if __name__ == "__main__":
    unittest.main()
