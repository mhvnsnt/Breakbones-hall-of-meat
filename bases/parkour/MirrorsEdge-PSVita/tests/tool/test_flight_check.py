"""Mutate a complete run one field at a time. Never modify a retail trace."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from flight_check import check, expected


class FlightCheck(unittest.TestCase):
    def test_bad_runs(self):
        points = ["A", "B", "C"]
        reference = [dict(frame=i*1800, hz=30, checkpoint=name, x=0, y=0, z=0,
                          result="pass" if i == 2 else "running", order_errors=0,
                          scripts=0, natives=0, actions=0, streaming=0,
                          actors=100, enemies=2, doors=i, lifts=i, stalled_ms=300,
                          memory_bytes=1024, deaths=0, planned=0)
                     for i, name in enumerate(points)]
        self.assertEqual([], check(reference, points, reference, 2048))
        for field, value in dict(checkpoint="C", scripts=1, natives=1, actions=1, streaming=1,
                                 actors=99, enemies=0, doors=0, lifts=0, stalled_ms=5000,
                                 memory_bytes=2049, deaths=1, x=300, missing_draws=1, hull_sinks=1, hull_held=1).items():
            with self.subTest(field=field):
                rows = [r.copy() for r in reference]
                rows[1][field] = value
                self.assertTrue(check(rows, points, reference, 2048), field)
        self.assertTrue(check(reference[::2], ["A", "C"]))
        # A nearby checkpoint sample cannot substitute for the minute reading.
        rows = [r.copy() for r in reference]
        rows[1]["frame"] -= 1
        rows.insert(2, dict(rows[1], frame=1801))
        self.assertIn("missing minute at 1800", check(rows, points))
        self.assertTrue(check(reference[:-1], ["A", "B"]))
        self.assertTrue(check(reference, points, reference[:1]))

    def test_checkpoint_absent_after_a_resume(self):
        lines = ["check A 1", "run 1 2 3 4 5", "check B 1", "check C 1 resumed  # lift", "check D 1"]
        self.assertEqual(["A", "B", "C", "D"], expected(lines))
        self.assertEqual(["A", "B", "C", "D"], expected(lines, "A"))
        self.assertEqual(["B", "D"], expected(lines, "B"))
        self.assertEqual(["C", "D"], expected(lines, "C"))


if __name__ == "__main__":
    unittest.main()
