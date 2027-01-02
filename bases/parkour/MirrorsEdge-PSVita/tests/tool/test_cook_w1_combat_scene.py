from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from cook_w1_combat_scene import cook, validate_scene


LOG = ("terrain example: weights sum to 255 at 81 samples\n"
       "terrain example: 2 layer weights, 0 of 162 differ from the alpha-map formula\n") * 5 + (
       "materials: 188/188 unique resolved (100.0%); 0 missing texture files\n"
       "probes: irradiance.probes, 227270 samples, 10668 occupied cells, cell 213.3 uu, 433160 B\n"
       "render textures: 87/87 loaded\n")


class W1CombatSceneTest(unittest.TestCase):
    def test_complete(self):
        validate_scene(LOG)

    def test_require_the_whole_extended_scene_only_when_requested(self):
        extra = "".join(LOG.splitlines(keepends=True)[:2])
        extended = extra + LOG.replace("188/188", "250/250").replace("87/87", "115/115")
        validate_scene(extended, through_gate=True)
        with self.assertRaises(ValueError):
            validate_scene(extended)
        for bad in (LOG, extended.replace("115/115", "112/112"), extended[len(extra):]):
            with self.assertRaises(ValueError):
                validate_scene(bad, through_gate=True)

    def test_silent_fallbacks(self):
        for before, after in (("188/188", "187/188"), ("188/188", "187/187"), ("0 missing", "10 missing"),
                              ("weights sum", "ignored"), ("0 of 162", "1 of 162"),
                              ("87/87 loaded", "86/87 loaded"), ("probes:", "missing:"),
                              ("213.3 uu", "8929.8 uu"), ("10668 occupied", "0 occupied")):
            with self.subTest(before=before), self.assertRaises(ValueError):
                validate_scene(LOG.replace(before, after, 1))

    def test_never_reuse_an_old_output_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaises(FileExistsError):
                cook(root, root, root, root, True)
            self.assertEqual(list(root.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
