import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import film_check


def film(colour=60., places=100, grey=0):
    return {f"{i},0,0": [colour * (.3 if i < grey else 1), 8., 120.] for i in range(places)}


class FilmCheck(unittest.TestCase):
    def test_the_same_colours_are_green(self):
        self.assertEqual(film_check.compare(film(), film(59))[0], [])

    def test_less_colour_is_refused(self):
        self.assertIn("colour 0.88", film_check.compare(film(), film(52.8))[0][0])

    def test_grey_places_are_refused_although_the_median_is_good(self):
        self.assertEqual(film_check.compare(film(), film(grey=20))[0], [])
        self.assertIn("30% of the places", film_check.compare(film(), film(grey=30))[0][0])

    def test_too_few_places_prove_nothing(self):
        self.assertIn("only 10 places", film_check.compare(film(), film(places=10))[0][0])

    def test_a_film_of_another_run_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            record, path = Path(d, "frames.bin"), Path(d, "film.json")
            record.write_bytes(b"one")
            path.write_text(json.dumps(dict(record="0" * 64, places=film())))
            with self.assertRaisesRegex(ValueError, "another run"):
                film_check.load(path, record)
            self.assertEqual(film_check.main(["compare", str(path), d]), 0)
            self.assertEqual(film_check.main(["compare", str(path), str(record)]), 2)

    def test_the_film_and_the_record_meet_at_the_end_of_the_loading_screen(self):
        try:
            import numpy as np
        except ImportError:
            self.skipTest("numpy")
        page = np.full((film_check.HEIGHT, film_check.WIDTH, 3), 255, np.uint8)
        red, dark = np.zeros_like(page), np.zeros_like(page)
        red[..., 0] = 200
        # Half a second of menu, one of loading, one second at the first place, one at the second.
        frames = [dark] * 2 + [page] * 4 + [red] * 4 + [dark] * 4
        rows = [dict(start=5_000_000 + i * 33_333, x=0. if i < 30 else 5000., y=0., z=0.) for i in range(60)]
        seen = film_check.places(frames, rows)
        self.assertEqual({k: v[0] for k, v in seen.items()}, {"0,0,0": 200., "5,0,0": 0.})
        with self.assertRaisesRegex(ValueError, "no loading screen"):
            film_check.places([red], rows)


if __name__ == "__main__":
    unittest.main()
