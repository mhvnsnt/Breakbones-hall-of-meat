"""The Office handoff can look like an animation spike."""
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import office_bench as bench


class FootstepTest(unittest.TestCase):
    def test_skip_only_the_handoff(self):
        def row(i):
            return dict(frame=i, tick=10000, interval=33000, flags=0, collision=1000,
                        anim=1000, x=3500, y=1500, z=13000)

        office = [row(i) for i in range(1, 101)]
        office[0].update(x=4200, y=2300)
        office[-2].update(anim=7000, tick=17000)
        office[-1].update(anim=200000, tick=300000)
        vent = [row(i) for i in range(1, 513)]
        with patch.object(bench, "display_stats", return_value={}):
            for tick in (300000, 0):
                with self.subTest(handoff_tick=tick):
                    office[-1]["tick"] = tick
                    result = bench.summarize(office, vent, "")
                    self.assertEqual(result["foot"], 1)
                    self.assertEqual(result["excess"], 7.0)


if __name__ == "__main__":
    unittest.main()
