import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/cook_check"))
import cook_check

HEAD = "material\tflags\ttexture\trule\n"


class CookCheck(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        self.known = self.root / "known.tsv"
        self.write("E2", "Glass\t1\t-\tgraph diagnostic=runtime-view\nWall\t0\ta.vtex\tgraph BC1\n")
        self.assertEqual(self.run_check("--freeze"), 0)

    def write(self, scene, rows):
        path = self.root / "out" / scene / "materials.tsv"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(HEAD + rows, encoding="utf-8")

    def run_check(self, *more):
        return cook_check.main([str(self.root / "out"), "--known", str(self.known), *more])

    def test_unchanged_is_green(self):
        self.assertEqual(self.run_check(), 0)

    def test_new_material_is_red(self):
        self.write("E2", "Glass\t1\t-\tgraph diagnostic=runtime-view\nWall\t0\ta.vtex\tx diagnostic=runtime-view\n")
        self.assertEqual(self.run_check(), 1)

    def test_new_reason_is_red(self):
        self.write("E2", "Glass\t1\t-\tgraph diagnostic=runtime-view diagnostic=missing master\n")
        self.assertEqual(self.run_check(), 1)

    def test_more_draws_is_red(self):
        self.write("E2", "Glass\t1\t-\tgraph diagnostic=runtime-view\n" * 2)
        self.assertEqual(self.run_check(), 1)

    def test_new_scene_is_red(self):
        self.write("E3", "Glass\t1\t-\tgraph diagnostic=runtime-view\n")
        self.assertEqual(self.run_check(), 1)

    def test_fixed_material_is_green(self):
        self.write("E2", "Glass\t1\t-\tgraph BC3\n")
        self.assertEqual(self.run_check(), 0)

    def test_missing_scene_is_red(self):
        (self.root / "out/E2/materials.tsv").unlink()
        self.write("E3", "Wall\t0\ta.vtex\tgraph BC1\n")
        self.assertEqual(self.run_check(), 1)

    def test_empty_cook_is_an_error(self):
        self.write("E2", "")
        self.assertEqual(self.run_check(), 2)
        (self.root / "out/E2/materials.tsv").unlink()
        self.assertEqual(self.run_check(), 2)


if __name__ == "__main__":
    unittest.main()
