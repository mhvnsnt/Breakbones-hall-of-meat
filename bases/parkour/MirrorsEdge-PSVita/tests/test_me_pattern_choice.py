"""The choice of the surfaces whose pattern stands apart (tools/me_pattern_choice.py)."""
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'tools'))
import me_pattern_choice as choice

KB = 1024


def made(rows):
    """{surface: (image, bytes of it, {zone: (error, pixels, bytes of charts)})} as the tables of the program"""
    off = {k: {z: v[:2] for z, v in zones.items() if v[1]} for k, (_, _, zones) in rows.items()}
    light = {k: {z: v[2] for z, v in zones.items()} for k, (_, _, zones) in rows.items()}
    return {k: v for k, v in off.items() if v}, light, {k: (name, size) for k, (name, size, _) in rows.items()}


class Choice(unittest.TestCase):
    def test_the_most_error_for_a_byte_comes_first(self):
        rows = {'large': ('a', 40 * KB, {'E1': (100, 1000, 900 * KB)}), 'floor': ('b', 40 * KB, {'E1': (90, 1000, 170 * KB)})}
        chosen, held = choice.choose(*made(rows), 1000 * KB, .01)
        self.assertEqual([c[0] for c in chosen], ['floor'])
        self.assertEqual(held['E1'], 210 * KB)

    def test_every_zone_keeps_its_budget(self):
        rows = {'both': ('a', 10 * KB, {'E1': (90, 1000, 10 * KB), 'E2': (0, 0, 80 * KB)}),
                'second': ('b', 10 * KB, {'E2': (50, 1000, 10 * KB)}), 'first': ('c', 10 * KB, {'E1': (300, 1000, 60 * KB)})}
        chosen, held = choice.choose(*made(rows), 90 * KB, .01)
        self.assertEqual([c[0] for c in chosen], ['first', 'second'])
        for zone in held:
            self.assertLessEqual(held[zone], 90 * KB)

    def test_one_image_is_paid_once_and_then_takes_the_free_surfaces(self):
        rows = {'seen': ('a', 40 * KB, {'E1': (90, 1000, 0)}), 'again': ('a', 40 * KB, {'E1': (20, 1000, 0)}),
                'never seen': ('a', 40 * KB, {'E1': (0, 0, 0)}), 'other': ('b', 40 * KB, {'E1': (0, 0, 0)})}
        chosen, held = choice.choose(*made(rows), 45 * KB, .01)
        self.assertEqual([c[0] for c in chosen], ['seen', 'again', 'never seen'])
        self.assertEqual(held['E1'], 40 * KB)

    def test_a_surface_without_gain_keeps_its_picture(self):
        rows = {'same': ('a', 1, {'E1': (5, 1000, 0)})}
        self.assertEqual(choice.choose(*made(rows), 1000 * KB, .01)[0], [])

    def test_reads_what_the_tools_write(self):
        with tempfile.TemporaryDirectory() as folder:
            gain, patterns = (pathlib.Path(folder) / n for n in ('gain.tsv', 'patterns.tsv'))
            gain.write_text('zone\tpattern\tview\tpixels\toff\nE7\tm|s|0\tt1\t10\t2.5\nE7\tm|s|0\tt2\t30\t1.5\n')
            patterns.write_text('4\tm|s|0\tA\t100\tx.vtex\t50\n4\tm|s|0\tB\t20\tx.vtex\t50\n')
            off, light, image = choice.read([('E7', [gain, patterns])])
        self.assertEqual((off['m|s|0'], light['m|s|0'], image['m|s|0']), ({'E7': (4.0, 40)}, {'E7': 120}, ('x.vtex', 50)))


if __name__ == '__main__':
    unittest.main()
