"""Offline stage2 config/kit gates; no device imports or accesses."""
import json
from pathlib import Path
import unittest

class Loader2Kit(unittest.TestCase):
    def test_stage2_and_both_controls_are_bounded(self):
        repo = Path(__file__).resolve().parents[2]
        d = json.loads((repo/'tools/console/sessions/dt-loader2-headless.json').read_text())
        self.assertTrue(d['headless'])
        modes = [dict(a['keys'])['async_load'] for a in d['arms']]
        self.assertEqual(modes.count('2'), 6)
        self.assertEqual(modes.count('1'), 2)
        self.assertEqual(modes.count('0'), 2)
        for a in d['arms']:
            self.assertEqual(a['kind'], 'headless')
            self.assertLessEqual(a['ticks'], 300)
            self.assertEqual(dict(a['keys'])['level_collision'], '1')
        self.assertIn('NOT implemented', d['note'])

if __name__ == '__main__':
    unittest.main()
