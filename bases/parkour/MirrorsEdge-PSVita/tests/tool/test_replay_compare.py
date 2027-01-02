"""python tests/tool/test_replay_compare.py"""
import contextlib
import io
import sys
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import replay_compare  # noqa: E402


def run(count=5, **change):
    rows = [dict(x=float(i), y=0., z=0., draws=10, triangles=100, frame=i) for i in range(count)]
    for name, (frame, value) in change.items():
        rows[frame][name] = value
    return [dict(scene="A.vsc", checkpoint="Start", rows=rows)]


class Compare(unittest.TestCase):
    def check(self, other, *words):
        out = io.StringIO()
        with unittest.mock.patch.object(replay_compare, "read", {"a": run(), "b": other}.get), \
                contextlib.redirect_stdout(out):
            code = replay_compare.main(["a", "b"])
        self.assertEqual(code, int(bool(words)), out.getvalue())
        for word in words or ("same path",):
            self.assertIn(word, out.getvalue())

    def test_the_same_run(self):
        self.check(run())

    def test_each_difference_is_named_with_its_frame(self):
        self.check(run(y=(3, 40.)), "elsewhere from frame 3 of A.vsc, up to 40.0")
        self.check(run(draws=(2, 9)), "draws differ on 1 of 5 frames from frame 2, between -1 and -1")
        self.check(run(triangles=(4, 130)), "triangles differ", "between +30")

    def test_a_shorter_run(self):
        self.check(run(4), "5 frames in the reference, 4 in the run")


if __name__ == "__main__":
    unittest.main()
