"""A guard in view who is not drawn, in the tables of ME_ROUTE_PEOPLE."""
from pathlib import Path
import contextlib
import io
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import route_people

HEAD = "frame zone person hidden health distance view clear row drawn rendered".split()


def table(*rows):
    return "\n".join("\t".join(map(str, row)) for row in (HEAD, *rows)) + "\n"


def person(frame, name="A", hidden=0, distance=2000, view=2, clear=1, row=0, drawn=1):
    return [frame, 3, name, hidden, 100, distance, view, clear, row, drawn, 1.5]


class RoutePeopleTest(unittest.TestCase):
    def read(self, *rows):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, "a.people")
            path.write_text(table(*rows), encoding="utf-8")
            sys.argv = ["route_people.py", str(path)]
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = route_people.main()
            return code, out.getvalue()

    def test_a_guard_without_a_row(self):
        code, text = self.read(person(10), person(10, "B", row=-1, drawn=0), person(11, "B", row=-1, drawn=0),
                               person(12, "B", row=7), person(40, "B", row=7, drawn=0))
        self.assertEqual(code, 1)
        self.assertIn("ticks 10 to 11, 2 of them, B, 2 without a row", text)
        self.assertIn("ticks 40 to 40, 1 of them, B, 0 without a row", text)

    def test_nobody_is_lost(self):
        out = dict(row=-1, drawn=0)
        code, text = self.read(person(10), person(10, "hidden", hidden=1, **out), person(10, "beside", view=1, **out),
                               person(10, "wall", clear=0, **out), person(10, "far", distance=15800))
        self.assertEqual(code, 0)
        self.assertNotIn("lost", text)
        self.assertIn("at most 5 of them, 4 not hidden, 4 touching the picture, 2 in view", text)


if __name__ == "__main__":
    unittest.main()
