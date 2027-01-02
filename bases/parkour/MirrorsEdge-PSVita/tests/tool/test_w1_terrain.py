from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from cook_w1_combat_scene import validate_river, validate_terrain_bake


class W1TerrainTest(unittest.TestCase):
    def test_require_the_component_diffuse_on_the_river_and_its_falls(self):
        header = "material,texture,blend\n"
        water = "BloodAndWater_Mat,W1_BloodAndWater,translucent\n"
        lip = "BloodWaterfall_Mat,W1_BloodAndWater,opaque\n"
        ordinary = "WaterFallBig_Mat,WaterFall,translucent\n"
        valid = header + 2 * water + 2 * lip + 5 * ordinary
        with tempfile.TemporaryDirectory() as tmp:
            census = Path(tmp) / "census.csv"
            census.write_text(valid, encoding="utf-8")
            validate_river(census)
            for before, after in ((water, ""), (water, "TilingPaper_Mat,TilingPape_DM,opaque\n"),
                                  (water, "BloodAndWater_Mat,T_Base_Tile_DetailNormal,opaque\n"),
                                  (water, "BloodAndWater_Mat,QMeatGround_DM,opaque\n"),
                                  (water, water.replace("translucent", "opaque")),
                                  (lip, lip.replace("opaque", "translucent")),
                                  (lip, ordinary), (ordinary, lip), (lip, water)):
                with self.subTest(after=after), self.assertRaises(ValueError):
                    census.write_text(valid.replace(before, after, 1), encoding="utf-8")
                    validate_river(census)

    def test_require_the_combat_layers_and_bounded_albedo(self):
        terrain = "terrain Chapter1_W1_VoT_05.Terrain_0: "
        layers = "".join(f"{terrain}layer {i} sample source mip 0 (512x512)\n" for i in range(3))
        log = layers + terrain + "37x33, 58/72 components drawn, 1856 tris, albedo 2048x2048 (10 mips)\n"
        validate_terrain_bake(log)
        for before, after in (("mip 0", "mip 1"), ("layer 1", "ignored"), ("10 mips", "9 mips"),
                              ("2048x2048", "4096x4096"), ("2048x2048", "2048x1024")):
            with self.subTest(after=after), self.assertRaises(ValueError):
                validate_terrain_bake(log.replace(before, after, 1))


if __name__ == "__main__":
    unittest.main()
