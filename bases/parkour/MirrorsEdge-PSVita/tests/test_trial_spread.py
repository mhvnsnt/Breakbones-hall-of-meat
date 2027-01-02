"""A difference counts only against the spread of identical runs."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import trial_spread


def run(tick, intervals=None, x=0.):
    intervals = intervals or [40000] * 100
    return [dict(tick=tick, interval=t, frame=i, x=x, y=0., z=0.) for i, t in enumerate(intervals, 1)]


class SpreadTest(unittest.TestCase):
    def test_a_gain_under_twice_the_spread_is_not_proven(self):
        plain = [run(37000), run(37500)]
        value, change, spread, proven = trial_spread.compare(plain, [run(36300), run(36400)], "tick", trial_spread.middle)
        self.assertAlmostEqual(value, 37.25)
        self.assertAlmostEqual(change, -.9)
        self.assertAlmostEqual(spread, .5)
        self.assertFalse(proven)
        self.assertTrue(trial_spread.compare(plain, [run(36000), run(36100)], "tick", trial_spread.high)[3])
        # One run has no spread to compare with.
        self.assertFalse(trial_spread.compare(plain, [run(30000)], "tick", trial_spread.middle)[3])

    def test_single_frames(self):
        worst, slow, longest = trial_spread.singles(run(1, [40000] * 50 + [100000] * 12 + [40000] * 50))
        self.assertAlmostEqual(worst, 10)
        self.assertAlmostEqual(slow, 100 * 1.2 / 5.2)
        self.assertEqual(longest, 100)
        self.assertIsNone(trial_spread.singles(run(1, [40000] * 5))[0])

    def test_held_time_is_in_seconds_of_29_pictures(self):
        self.assertEqual(trial_spread.held(run(1, [33333] * 100)), 100)
        # One picture of 200 ms spoils itself and the 27 after it: the 28th makes 29 pictures with it in one second.
        times = [33333] * 60 + [200000] + [33333] * 60
        first = 30  # the first second of play ends in picture 31
        self.assertAlmostEqual(trial_spread.held(run(1, times)),
                               100 * (1 - (200000 + 27 * 33333) / sum(times[first:])), delta=.01)
        self.assertIsNone(trial_spread.held(run(1, [33333] * 5)))

    def test_spare_frames_wait_at_the_cap(self):
        rows = [dict(interval=i, join=j) for i, j in ((33400, 5000), (33400, 100), (28000, 2000), (45000, 5000))]
        self.assertEqual(trial_spread.spare(rows), 50)

    def test_a_late_frame_waits_for_its_own_tick_or_for_the_frame_before(self):
        def frame(interval, tick, draw=5000, gpu=9000):
            return dict(interval=interval, tick=tick, snapshot=1000, skin=8000, prepare=0, draw=draw, gpu_vertex=3000,
                        gpu_fragment=gpu, own_script=tick // 2)
        rows = [frame(33000, 9000), frame(45000, 41000), frame(33000, 9000, draw=30000), frame(41000, 21000),
                frame(33000, 9000, gpu=39000), frame(40000, 19000)]
        share, longest, own = trial_spread.late(rows)
        self.assertEqual(share, 60)
        for name in ("tick", "render job", "GPU"):
            self.assertAlmostEqual(longest[name], 100 / 3)
        self.assertAlmostEqual(own["own_script"], 13.5)
        self.assertEqual(trial_spread.late([frame(33000, 9000)] * 3)[0], 0)

    def test_a_room_that_never_changes_is_a_fault(self):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "boot.log"
            log.write_text("stream_room from=1 us=0 0 0\nstream_room from=4 us=0 0\n", encoding="utf-8")
            self.assertIn("5 frames", trial_spread.room_fault(folder))
            log.write_text("stream_room from=1 us=0 8000 0\n", encoding="utf-8")
            self.assertIsNone(trial_spread.room_fault(Path(folder) / "frames.bin"))
            log.write_text("stream_tick frame=1\n", encoding="utf-8")  # the old rule has no room
            self.assertIsNone(trial_spread.room_fault(folder))

    def test_another_route_is_refused(self):
        with self.assertRaisesRegex(ValueError, "not the same route, 100 of 100"):
            trial_spread.same_route([("a", [run(1)]), ("b", [run(1, x=3.)])])


if __name__ == "__main__":
    unittest.main()
