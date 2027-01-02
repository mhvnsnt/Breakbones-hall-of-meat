import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from cook_w1_spawn_scene import validate_source_map


class W1SpawnSourceMapTest(unittest.TestCase):
    def validate(self, rows):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "source.csv"
            path.write_text("first_index,count,level\n" + rows, encoding="utf-8")
            validate_source_map(path)

    def test_static_benchmark_geometry_does_not_cover_game_start(self):
        with self.assertRaisesRegex(ValueError, "Chapter1_W1_VoT_01"):
            self.validate(
                "0,3,Chapter1_W1_MHGATE_01\n"
                "3,3,Chapter1_W1_VoT_06b\n"
                "6,0,Chapter1_W1_VoT_01\n"
            )

    def test_accepts_spawn_corridor_and_fight_geometry(self):
        self.validate(
            "0,3,Chapter1_W1_VoT_01\n"
            "3,3,Chapter1_W1_VoT_02\n"
            "6,3,Chapter1_W1_VoT_03\n"
            "9,3,Chapter1_W1_VoT_06b\n"
        )
