"""The file of gpu_measure.flag, made up here."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gpu_scenes


def frame(number, scenes, waited, layout=gpu_scenes.FRAME, most=gpu_scenes.MOST):
    pad = [0] * (most - len(scenes))
    column = lambda k: [s[k] for s in scenes] + pad
    return layout.pack(5000000, number, sum(1 << kind for kind in {s[0] for s in scenes}), *column(1), *column(2), *column(3), waited,
                                 *column(0), len(scenes))


def chunk(*frames, lost=0, version=1, layout=gpu_scenes.FRAME):
    names = b"".join(n.ljust(16, b"\0") for n in (b"world", b"haze", b"last")).ljust(512, b"\0")
    return gpu_scenes.HEADER.pack(b"MEGS", version, layout.size, len(frames), lost, 3, b"E1", b"Avenue", names) + b"".join(frames)


class SceneTest(unittest.TestCase):
    def read(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "run.gpu"
            path.write_bytes(data)
            return gpu_scenes.read(path)

    def test_work_of_each_scene(self):
        self.assertEqual({m: gpu_scenes.layout(m).size for m in (16, 15, 14, 13, 11)}, {16: 232, 15: 216, 14: 208, 13: 192, 11: 168})
        self.assertEqual(gpu_scenes.FRAME.size, 232)
        self.assertEqual(gpu_scenes.HEADER.size, 640)
        # id, submit, vertex, fragment. The vertices of the last scene end after the haze: they are no work of its pixels.
        one = frame(7, [(0, 9000, 4000, 20000), (1, 9100, 20000, 23000), (2, 9500, 24000, 25000)], 0b101 << 16 | 0b101)
        first, second = self.read(chunk(one) + chunk(one, one, lost=3))
        self.assertEqual((first["scene"], first["checkpoint"], second["lost"], len(second["frames"])), ("E1", "Avenue", 3, 2))
        got = first["frames"][0]
        self.assertEqual((got["frame"], [s["work"] for s in got["scenes"]]), (7, [16000, 3000, 1000]))
        self.assertEqual([s["fragment_waited"] for s in got["scenes"]], [True, False, True])
        rows = {r[0]: r for r in gpu_scenes.summary(second["frames"])}
        self.assertEqual((rows["all"][2], rows["haze"][5]), (20., 1.))

    def test_a_file_of_each_older_layout(self):
        new = chunk(frame(2, [(0, 1, 2, 30)], 0))
        for most in (15, 14, 13, 11):
            old = gpu_scenes.layout(most)
            whole = [(k % 3, k, k, 10 * k + 10) for k in range(most)]  # every place of the record is used
            first, second = self.read(chunk(frame(1, whole, 1 << 16 + most - 1, old, most), layout=old) + new)
            got = first["frames"][0]["scenes"]
            self.assertEqual([(s["name"], s["submit"], s["fragment"]) for s in got],
                             [(("world", "haze", "last")[k % 3], k, 10 * k + 10) for k in range(most)])
            self.assertEqual([s["fragment_waited"] for s in got], [False] * (most - 1) + [True])
            self.assertEqual([s["work"] for s in second["frames"][0]["scenes"]], [28])

    def test_a_frame_with_more_scenes_than_room_is_told(self):
        whole = [(k % 2, k, k, k + 1) for k in range(16)]
        fits, more = frame(1, whole, 0), bytearray(frame(2, whole, 0))
        struct.pack_into("<I", more, 12, 0b111)
        self.assertEqual(gpu_scenes.cut(self.read(chunk(fits, bytes(more)))[0]["frames"]), 1)

    def test_a_broken_file_is_refused(self):
        whole = chunk(frame(1, [(0, 1, 2, 3)], 0))
        for bad in (whole[:-1], whole[:100], chunk(version=2), b"MEFP" + whole[4:]):
            with self.assertRaises(ValueError):
                self.read(bad)


if __name__ == "__main__":
    unittest.main()
