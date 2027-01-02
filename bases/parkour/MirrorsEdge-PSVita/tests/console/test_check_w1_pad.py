"""Controller regression checks without game packages."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
import check_w1_pad as pad


class PadTest(unittest.TestCase):
    def test_gate_requires_both_packages_visible_after_the_clear(self):
        samples = list(pad.samples("gate"))
        self.assertEqual(len(samples), 6570)
        self.assertEqual(samples[:6240], list(pad.samples("clear")))
        self.assertEqual([row.split()[1] for row in samples[6240:]], ["182"] * 61 + ["128"] * 269)
        log = "".join(f"stream f{f} Chapter1_W1_VoT_06{s} loaded 1 visible {v} actors 850\n"
                      for f, v in ((6375, 0), (6376, 1)) for s in ("", "_S"))
        log += ("pawn bit hash rows 6570 digest 8e02b389c3f908e1\n"
                "streaming 79 levels (1 initial), 14 loaded, 0 failed; 7 requests, 33 events, 727 actors\n")
        pad.check_gate(log)
        for bad in (log.replace("06_S", "06b_S"), log.replace("6376", "6377"),
                    log.replace("0 failed", "1 failed"), log.replace("visible 1", "visible 0")):
            with self.assertRaises(ValueError):
                pad.check_gate(bad)

    def test_combat_recording_uses_only_physical_pad_samples(self):
        rows = [row.split() for row in pad.samples("clear")]
        self.assertEqual(len(rows), 6240)
        self.assertTrue(all(row[3:6] == ["128", "128", "0"] for row in rows))
        self.assertTrue(all(row[-1] == "0" for row in rows[6000:]))
        with self.assertRaisesRegex(ValueError, "damage"):
            pad.check_clear("combat frame f6239 camera=1 bound=0 drawn=0 live=0 \n")

    def test_idle_uses_only_the_initial_stick_push(self):
        rows = [row.split() for row in pad.samples("wait")]
        self.assertEqual(len(rows), 2220)
        self.assertTrue(all(row[1:] == ["128", "128", "128", "128", "0", "0"] for row in rows[54:]))
        self.assertEqual(sum(row[2] == "0" for row in rows), 24)
        self.assertEqual(len(list(pad.samples("encounter"))), 3180)

    def test_camera_cannot_collapse_or_skip_a_sample_after_reloading(self):
        log = "".join(
            f"pose frame {f} t 1.0 loc (0.50, -12.00, -3.25)\n"
            f"pad f{f} 0.033 camera (200.50 -12.00 88.00) rot (0 0 0)\n"
            for f in range(810, 2101, 30))
        self.assertEqual(pad.wait_camera(log), {"samples": 44, "min_xy_uu": 200.0})
        with self.assertRaisesRegex(ValueError, "Missing"):
            pad.wait_camera(log.replace("pad f1110", "gap"))
        with self.assertRaisesRegex(ValueError, "pushed"):
            pad.wait_camera(log.replace("f1110 0.033 camera (200.50", "f1110 0.033 camera (0.55"))
