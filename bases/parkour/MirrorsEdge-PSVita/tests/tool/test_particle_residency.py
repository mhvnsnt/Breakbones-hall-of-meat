"""The ME draw path must never admit a texture, even on a miss."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2] / "src"


def body(source, name):
    start = source.index("Renderer::" + name + "(")
    return source[start:source.index("\n}", start)]


class ParticleResidency(unittest.TestCase):
    def test_level_allocations_have_priority(self):
        scene = (ROOT / "vita/scene_app.cpp").read_text(encoding="utf-8")
        self.assertLess(scene.index("renderer.open_levels("), scene.index("renderer.init_particle_looks("))
        self.assertLess(scene.index("renderer.init_particle_looks("), scene.index("render_owner.submit("))

    def test_no_lazy_me_admission(self):
        source = (ROOT / "vita/particle_render.cpp").read_text(encoding="utf-8")
        prepare = body(source, "prepare_particle_textures")
        me = re.sub(r"#else.*?#endif", "", prepare, flags=re.S)
        for name in ("stage_particle_looks", "draw_particle_looks", "draw_smoke_picture",
                     "draw_half_smoke", "bind_particle_look"):
            me += body(source, name)
        self.assertNotRegex(me, r"publish_particle_textures|admit_particle_texture|read_vita_texture|scan_vita_texture_chain|"
                                r"\b(?:fopen|fclose|malloc|calloc|realloc|new|alloc_block|stable_sort)\b|"
                                r"particle_textures_\[")
        header = (ROOT / "vita/render.h").read_text(encoding="utf-8")
        self.assertIn("SmokePlan plan;", header)
        half = (ROOT / "vita/particle_smoke.h").read_text(encoding="utf-8")
        self.assertNotIn("std::stable_sort(", half)

    def test_mall_budget_and_fallback(self):
        source = (ROOT / "vita/particle_render.cpp").read_text(encoding="utf-8")
        fixed = re.search(r"#ifdef ME_VITA\s+constexpr size_t texture_bytes = (\d+) \* 1024 \* 1024", source)
        if fixed:
            self.assertLessEqual(int(fixed[1]) << 20, ((852224 + 262143) // 262144) * 262144)
        init = body(source, "init_particle_looks")
        self.assertIn("publish_particle_textures(", init)
        publish = body(source, "publish_particle_textures")
        self.assertIn("particle_texture_mem_.arena.preload(files, free_particle_video()", publish)
        self.assertIn("SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW", publish)
        smoke = body(source, "init_half_smoke")
        self.assertLess(smoke.rindex("particle_video_room(free_particle_video())"), smoke.index("alloc_block("))

    def test_arrival_after_join_before_submission(self):
        source = (ROOT / "vita/scene_app.cpp").read_text(encoding="utf-8")
        publish = source[source.index("auto publish_levels ="):source.index("std::vector<particles::VisualCommand>")]
        self.assertIn("renderer.publish_particle_textures(", publish)
        self.assertLess(publish.index("settle_draw();"), publish.index("renderer.publish_particle_textures("))
        self.assertLess(publish.index("session.commit_zone_swap("), publish.index("renderer.publish_particle_textures("))
        self.assertIn("particle_pictures(*life,", publish)
        self.assertIn("particle_pictures(*life,", source[source.index("renderer.init_particle_looks("):])
        pictures = (ROOT / "vita/particle_pictures.h").read_text(encoding="utf-8")
        self.assertIn('linker.find("FX_ExplosionEffects.Effects")', pictures)
        self.assertIn("linker.export_children(group, base)", pictures)
        self.assertIn("particles::decode(system, true)", pictures)
        self.assertNotIn("publish_particle_textures(", source[source.index("render_owner.submit("):])


if __name__ == "__main__":
    unittest.main()
