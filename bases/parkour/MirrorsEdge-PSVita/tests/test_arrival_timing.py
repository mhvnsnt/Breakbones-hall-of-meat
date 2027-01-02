"""Owner and scene clocks in cumulative streaming reports."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from arrival_timing import arrivals


class ArrivalTest(unittest.TestCase):
    swap = "zone swap triggered at frame=10 arrival_tick_ms=1.050"
    row = ("arrival owner f27 read_us=2 decompress_us=3 link_us=4 instantiate_us=5 "
           "collision_us=6 beginplay_us=7 kismet_us=8 unload_us=9 detach_us=11 gc_us=10 other_us=35 total_us=100")

    def test_only_final_tick_and_outer_remainder(self):
        rows = list(arrivals([self.swap, self.row, self.swap, self.row, self.row.replace("f27", "f51")]))
        self.assertEqual(rows, [[10, frame, 2, 3, 4, 5, 6, 7, 8, 9, 11, 10, 985, 1050] for frame in (27, 51)])

    def test_no_invented_breakdown(self):
        for log in ([self.swap], [self.swap, self.row, self.swap, self.row],
                    [self.swap, self.row.replace("gc_us=10", "gc_us=9")],
                    [self.swap.replace("1.050", "0.099"), self.row]):
            with self.assertRaises(ValueError):
                list(arrivals(log))


if __name__ == "__main__":
    unittest.main()
