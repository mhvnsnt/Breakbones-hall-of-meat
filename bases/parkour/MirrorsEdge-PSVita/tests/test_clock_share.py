"""The same ticks at two clocks give the share of each phase that waits on memory."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import clock_share
import frame_probe


def window(path, tick, script, pose, x=1.):
    body = b""
    for frame in range(1, 21):
        row = dict.fromkeys(frame_probe.FIELDS, 0)
        row.update(interval=40000, tick=tick, frame=frame, x=x + frame, own_script=script // 2, own_pose=pose // 2)
        body += frame_probe.RECORD.pack(*(row[name] for name in frame_probe.FIELDS))
    path.write_bytes(struct.pack("<4sIIII64s44s", b"MEFP", frame_probe.VERSION, frame_probe.RECORD.size, 20, 0, b"E3", b"Office") + body)
    return path


class ShareTest(unittest.TestCase):
    def test_work_grows_with_the_clock_and_a_wait_does_not(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            fast = [window(d / "a", 30000, 6000, 3000), window(d / "b", 30000, 6000, 3000)]
            slow = window(d / "c", 35000, 8000, 3000)
            count, median, rows = clock_share.compare(fast, [slow], (444, 333))
            self.assertEqual(count, 20)
            got = {name: every for name, every, _ in rows}
            self.assertAlmostEqual(median, 35 / 30)
            self.assertAlmostEqual(got["tick"][3], .5)
            self.assertAlmostEqual(got["own_script"][3], 0)
            self.assertAlmostEqual(got["own_pose"][3], 1)
            self.assertNotIn("own_aim", got)

    def test_other_places_are_refused(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            with self.assertRaisesRegex(ValueError, "20 at another place"):
                clock_share.compare([window(d / "a", 1, 2, 2)], [window(d / "b", 1, 2, 2, x=5.)], (444, 333))


if __name__ == "__main__":
    unittest.main()
