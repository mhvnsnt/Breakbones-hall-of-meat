"""Headless templates remain bounded, profiled separately and parseable offline."""
import json
from pathlib import Path
import sys
import unittest
REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO/'tools/console'))
from session import Arm, config_text
import headless

class HeadlessTest(unittest.TestCase):
    def setUp(self):
        self.template = json.loads((REPO/'tools/console/sessions/de-w1-headless.json').read_text())

    def test_start_and_fight_clean_profile_pairs(self):
        arms = [Arm(a['name'], a['kind'], a) for a in self.template['arms']]
        self.assertEqual(len(arms), 4)
        for i in (0, 2):
            clean, profile = arms[i:i+2]
            self.assertTrue(clean.paced)
            self.assertEqual(clean.ticks, 240)
            a, b = config_text(clean, ''), config_text(profile, '')
            self.assertEqual(a.replace('exclusive_profile 0', 'exclusive_profile 1'), b)
            self.assertIn('mode headless\n', a)
            self.assertIn('profile 0\nbitdump 0\nmemory 1\n', a)
        self.assertEqual(arms[0]['levels'], ['Chapter1_W1_P'])
        self.assertIn('Chapter1_W1_VoT_06_NPC', arms[2]['levels'])

    def test_evaluate_headless_and_missing_measurements(self):
        a = self.template['arms'][0]
        arm = Arm(a['name'], a['kind'], a)
        text = ('scenario result ok (exit 0)\nscript error groups 0\n'
                'streaming 79 levels (0 initial), 13 loaded, 0 failed;\n'
                '240 ticks of 0.0333 s: 2400.0 ms total, 10.000 ms per tick, 11445 steps per tick\n'
                'tick ms min 1 median 2 p99 3 max 4\nmemory at end: heap used 123 B\nheap after arena 234 used 123 free 111\n')
        self.assertEqual(headless.evaluate(arm, text, {})['ticks'], 240)
        for old, new in [('0 failed;', '1 failed;'), ('scenario result ok', 'scenario result failed'),
                         ('tick ms min ', ''), ('memory at end', 'missing memory')]:
            with self.assertRaises(AssertionError):
                headless.evaluate(arm, text.replace(old, new), {})
        diagnostic = Arm('heap', 'headless', dict(a, keys=[['heap_high_water', '1']]))
        with self.assertRaises(AssertionError): headless.evaluate(diagnostic, text, {})
        headless.evaluate(diagnostic, text + 'heap high_water_cpp_alloc_bytes 456\n', {})
        profile = Arm('profile', 'headless', dict(a, exclusive_profile=1))
        with self.assertRaises(AssertionError): headless.evaluate(profile, text, {})


class LevelCollisionHeadlessTest(unittest.TestCase):
    def test_measurement_template_requires_cached_stream(self):
        spec = json.loads((REPO/'tools/console/sessions/do-levelbvh-headless.json').read_text())
        self.assertTrue(spec['level_collision'])
        self.assertEqual(len(spec['arms']), 6)
        for a in spec['arms']:
            self.assertEqual(dict(a['keys'])['level_collision'], '1')
            self.assertIn('level_collision 1\n', config_text(Arm(a['name'], a['kind'], a), ''))
        stream = spec['arms'][-1]
        self.assertEqual(dict(stream['keys'])['stream_request'], '0:Chapter1_W1_VoT_06b')

    def test_fallback_and_missing_scripted_load_fail(self):
        spec = json.loads((REPO/'tools/console/sessions/do-levelbvh-headless.json').read_text())['arms'][-1]
        arm = Arm(spec['name'], spec['kind'], spec)
        text = ('scenario result ok (exit 0)\nscript error groups 0\n'
                'streaming 79 levels (0 initial), 13 loaded, 0 failed;\n'
                '240 ticks of 0.0333 s: 2400.0 ms total, 10.000 ms per tick, 11445 steps per tick\n'
                'tick ms min 1 median 2 p99 3 max 4\nmemory at end: heap used 123 B\nheap after arena 234 used 123 free 111\n'
                'heap high_water_cpp_alloc_bytes 456\nper-level fallbacks 0\n'
                'collision level X: cooked triangles 123\n'
                'scripted stream request frame 0 level Chapter1_W1_VoT_06b\n'
                'stream f1 Chapter1_W1_VoT_06b loaded 1 visible 1 actors 772\n')
        headless.evaluate(arm, text, {})
        for old, new in [('per-level fallbacks 0', 'per-level fallbacks 1'),
                         ('scripted stream request frame 0', 'missing request'),
                         ('stream f1 Chapter1_W1_VoT_06b loaded 1', 'missing load')]:
            with self.assertRaises(AssertionError):
                headless.evaluate(arm, text.replace(old, new), {})
        with self.assertRaises(AssertionError):
            headless.evaluate(arm, text+'COLLISION FALLBACK level X\n', {})


class AsyncLoaderHeadlessTest(unittest.TestCase):
    def test_async_template_retains_controls_and_barriers(self):
        spec = json.loads((REPO/'tools/console/sessions/ds-loader-headless.json').read_text())
        self.assertTrue(spec['async_load'])
        self.assertEqual(len(spec['arms']), 8)
        self.assertEqual(sum(dict(a['keys']).get('async_load') == '1' for a in spec['arms']), 6)
        for a in spec['arms']:
            self.assertIn('async_load ', config_text(Arm(a['name'], a['kind'], a), ''))
        self.assertIn('NOT qualified', (REPO/'tools/console/headless.py').read_text())

if __name__ == '__main__': unittest.main()
