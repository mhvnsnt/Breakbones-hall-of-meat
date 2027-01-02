import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from scene_materials_check import check

GOOD = "scene_materials zone=E0 frames=10 draws=900 no_material=0 no_texture=0 first=-\n"
BAD = "scene_materials zone=E2 frames=5 draws=400 no_material=400 no_texture=0 first=material 3\n"


class SceneMaterialsCheck(unittest.TestCase):
    def test_adds_the_lines_of_a_zone(self):
        self.assertEqual(check(GOOD + GOOD, ["E0"]), ({"E0": [20, 1800, 0, 0]}, []))

    def test_refuses_a_draw_without_material(self):
        self.assertEqual(len(check(GOOD + BAD)[1]), 1)

    def test_refuses_a_log_without_counts_or_without_a_zone(self):
        self.assertTrue(check("SP01 live checkpoint frame=1\n")[1])
        self.assertTrue(check(GOOD, ["E0", "E2"])[1])


if __name__ == "__main__":
    unittest.main()
