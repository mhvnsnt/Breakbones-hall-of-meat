import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "pc_oracle"))
import pose_table  # noqa: E402

ROWS = """T\t0\t30\t0.0333\t1.0\tstand
M\t0\t0\tpawn_0\tPawn\tMesh3p
N\t0\t0=root\t1=Hips
B\t0\t0\t0\t1\t0\t0\t0\t1\t0\t0\t0\t1\t0\t0\t0
B\t0\t0\t1\t1\t0\t0\t0\t1\t0\t0\t0\t1\t4\t5\t6
O\t0\t7\tControl\tControl_0\tcontrol:0:Hips
W\t0\t7\t48:3f800000\t4c:2
S\t0\t0\tRun\t1\t0.5
T\t1\t31\t0.0333\t1.0333\tstand
W\t1\t7\t48:3f000000
"""


class PoseTable(unittest.TestCase):
    def test_reads_every_row(self):
        t = pose_table.Table(ROWS.splitlines(True))
        self.assertEqual(t.names[0], {"root": 0, "Hips": 1})
        self.assertEqual(t.bones[0, 0][1][9:], [4, 5, 6])
        self.assertEqual(t.clips[0, 0], [("Run", 1, .5)])
        self.assertEqual(t.series(7, 0x48), [(0, 1), (1, .5)])
        self.assertEqual(t.words(7, 0), {0x48: 0x3f800000, 0x4c: 2})
        self.assertEqual(t.words(7, 1), {0x48: 0x3f000000, 0x4c: 2})

    def test_a_lost_bone_is_an_error(self):
        lost = [x for x in ROWS.splitlines(True) if not x.startswith("B\t0\t0\t0")]
        with self.assertRaises(ValueError):
            pose_table.Table(lost)


if __name__ == "__main__":
    unittest.main()
