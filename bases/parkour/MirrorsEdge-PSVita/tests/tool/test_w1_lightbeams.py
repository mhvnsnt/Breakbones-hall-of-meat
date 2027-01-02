from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from cook_w1_combat_scene import validate_lightbeams


class W1LightbeamTest(unittest.TestCase):
    def test_require_the_authored_mask_on_each_card(self):
        beam = "SunLightBeam_Wisp_Mat_INST,SunLightBeam_Mask,additive,1\n"
        variant = "SunLightBeam_Wisp_Mat_INST_test,SunLightBeam_Mask_test,additive,1\n"
        header = "material,texture,blend,two_sided\n"
        with tempfile.TemporaryDirectory() as tmp:
            census = Path(tmp) / "census.csv"
            census.write_text(header + 6 * beam + variant + "Other,DustPanner_01,opaque,0\n",
                              encoding="utf-8")
            validate_lightbeams(census)
            with self.assertRaises(ValueError):
                validate_lightbeams(census, through_gate=True)
            census.write_text(header + 10 * beam + variant, encoding="utf-8")
            validate_lightbeams(census, through_gate=True)
            with self.assertRaises(ValueError):
                validate_lightbeams(census)
            for bad in ("", variant.replace("Mask_test", "Mask"), variant.replace("additive", "opaque"),
                        variant.replace("SunLightBeam_Mask_test", "DustPanner_01_test")):
                with self.subTest(row=bad), self.assertRaises(ValueError):
                    census.write_text(header + 6 * beam + bad, encoding="utf-8")
                    validate_lightbeams(census)


if __name__ == "__main__":
    unittest.main()
