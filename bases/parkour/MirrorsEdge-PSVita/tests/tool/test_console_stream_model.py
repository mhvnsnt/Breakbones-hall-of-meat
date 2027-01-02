import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import console_stream_model as model  # noqa: E402


def run(reads, shows):
    return None, reads, shows


class Share(unittest.TestCase):
    def test_a_read_beside_the_display(self):
        # Alone 40 frames. Beside the display 100 frames, 80 of them shared: these did the work of 20.
        runs = [run([("A", 0, 40, 20)], []), run([("A", 10, 110, 20)], [("D", 20, 100)])]
        reads, shows = model.share(runs)
        self.assertEqual(reads, {"A": (40, .25)})
        self.assertEqual(shows, {"D": 80})

    def test_a_level_never_read_alone(self):
        # Its time alone comes from its work and from the others: twice the work.
        runs = [run([("A", 0, 40, 20), ("B", 100, 200, 30)], [("D", 100, 200)])]
        reads, _ = model.share(runs)
        self.assertEqual(reads["B"], (60, .6))
        self.assertEqual(reads["A"], (40, .6))  # the common share

    def test_a_read_never_stands_still(self):
        runs = [run([("A", 0, 20, 20)], []), run([("A", 0, 500, 20)], [("D", 0, 500)])]
        self.assertEqual(model.share(runs)[0]["A"], (20, model.LEAST))

    def test_the_first_load_counts_only_without_another(self):
        runs = [run([], [("D", -400, -100), ("D", 50, 90), ("E", -300, -200)])]
        self.assertEqual(model.share(runs)[1], {"D": 40, "E": 100})


if __name__ == "__main__":
    unittest.main()
