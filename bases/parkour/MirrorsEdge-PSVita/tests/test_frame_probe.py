"""Multiple frame probe formats can occur in an appended file."""
import contextlib
import io
import struct
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import frame_probe


class ProbeTest(unittest.TestCase):
    def test_post_counts_match_previous_submission_only(self):
        rows = [dict(frame=f, flags=flags) for f, flags in [
            (1, 0x300 | 16 | 32), (2, 64), (3, 32 | 64), (5, 64), (6, 8)]]
        self.assertEqual(frame_probe.post_updates(rows), (1, 2, 3, 1))

    def test_display_intervals(self):
        lines = ["other 1,1,1", "render cadence 1,10,10000 2,12,43000",
                 "render cadence 3,16,110000 5,22,210000", "render cadence 1,30,310000"]
        self.assertEqual(frame_probe.cadence(lines),
                         dict(frames=2, missed=1, percent=50., lost=2, fps=20.))
        self.assertIsNone(frame_probe.cadence(lines[-1:]))

    def test_mixed_versions(self):
        def chunk(version, tail):
            record = struct.pack("<Q16I3fI2HI", 42, 33333, *range(1, 16), 1., 2., 3., 9, 8, 0, 7) + tail
            return struct.pack("<4sIIII64s44s", b"MEFP", version, len(record), 1, 0, b"E3", b"Office") + record

        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "probe.bin"
            path.write_bytes(chunk(1, b"") + chunk(2, struct.pack("<8I", *range(100, 107), 81000))
                             + chunk(3, struct.pack("<18I", *range(18)))
                             + chunk(4, struct.pack("<18I24H", *range(18), *range(24)))
                             + chunk(5, struct.pack("<18I24HI2H", *range(18), *range(24), 1500, 20, 75)))
            first, second, third, fourth, fifth = frame_probe.read(path)
            self.assertNotIn("sprites", fourth["rows"][0])
            self.assertEqual([fifth["rows"][0][k] for k in ("own_pose", "particles", "sprites", "covered")], [38, 1500, 20, 75])
            self.assertNotIn("own_aim", third["rows"][0])
            self.assertEqual(fourth["rows"][0]["own_script"], 2)  # units of 2 us
            self.assertEqual(fourth["rows"][0]["own_pose"], 38)
            self.assertEqual(frame_probe.summary(fourth["rows"])["own"]["aim"], .03)
            self.assertEqual(fourth["rows"][0]["capped"], "")
            self.assertEqual(third["rows"][0]["path"], 8)
            self.assertEqual(third["rows"][0]["lane_wait"], 17)
            self.assertNotIn("path", second["rows"][0])
            a, b = first["rows"][0], second["rows"][0]
            self.assertEqual(a["frame"], 7)
            self.assertNotIn("props", a)
            self.assertEqual(b["props"], 103)
            self.assertEqual(b["skinned_vertices"], 81000)
            self.assertEqual(frame_probe.summary([a, b])["stages"]["bindings"], .1)
            path.write_bytes(chunk(4, struct.pack("<18I24H", *range(18), *range(5), 0xffff, *range(18))))
            row = frame_probe.read(path)[0]["rows"][0]
            self.assertEqual((row["own_kismet"], row["capped"]), (131070, "own_kismet"))
            shown = io.StringIO()
            with contextlib.redirect_stdout(shown), unittest.mock.patch("sys.argv", ["probe", "--worst", "1", str(path)]):
                frame_probe.main()
            self.assertIn("frame 7: own_kismet at the 131.1 ms", shown.getvalue())
            self.assertIn("own_kismet >=131.1", shown.getvalue())
            path.write_bytes(chunk(2, b""))
            with self.assertRaises(ValueError):
                frame_probe.read(path)

    def test_particle_cost_against_the_frames_beside_it(self):
        def row(frame, gpu, flags=0, sprites=10):
            return dict(frame=frame, gpu_fragment=gpu, flags=flags, sprites=sprites, particles=1000, covered=50)
        rows = [row(1, 9000), row(2, 7000, frame_probe.NO_PARTICLES), row(3, 10000), row(4, 9000),
                row(5, 1000, frame_probe.NO_PARTICLES, 0), row(6, 9000),  # nothing to draw: no sample
                row(7, 1000, frame_probe.NO_PARTICLES), row(9, 9000)]     # a gap beside it: no sample
        cost = frame_probe.particle_cost(rows)
        self.assertEqual((cost["gpu_samples"], cost["gpu_ms"], cost["gpu_ms_per_screen"]), (1, 2.5, 5.))
        self.assertEqual((cost["cpu_ms"], cost["screens"]), (1., .5))
        self.assertIsNone(frame_probe.particle_cost([row(1, 9000, 0, 0)]))

    def test_bodies_and_places(self):
        def row(flags, vertices, skin, prepare, draw, x):
            return dict(flags=flags, skinned_vertices=vertices, skin=skin, prepare=prepare, draw=draw, x=x, y=0., z=0.)
        rows = [row(3 << 8, 7157, 20000, 5000, 9000, 0.), row(3 << 8 | 1, 20000, 10000, 5000, 9000, 100.),
                row(0, 7157, 3000, 5000, 6000, 900.), row(0, 7157 + 2 * 14201, 9000, 0, 6000, 901.)]
        self.assertEqual([frame_probe.bodies(r) for r in rows], [3, 3, 0, 2])
        none, two, three = frame_probe.by_bodies(rows)
        self.assertEqual((none["bodies"], none["frames"], none["skin_list"]), (0, 1, 8.))
        self.assertEqual((two["bodies"], two["work"], two["over"]), (2, 15., 0.))
        self.assertEqual((three["skin_list"], three["work_p90"], three["over"]), (20., 34., 50.))
        self.assertEqual(len(frame_probe.near(rows, (50., 0., 0.), 60)), 2)


if __name__ == "__main__":
    unittest.main()
