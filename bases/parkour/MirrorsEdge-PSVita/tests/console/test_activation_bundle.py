import json
from pathlib import Path
import sys
import unittest

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools/console'))
from session import Arm, config_text
import headless

class BundleKit(unittest.TestCase):
    def test_w1_raw_bundle_mode_matrix_and_subphase_probes(self):
        d=json.loads((ROOT/'tools/console/sessions/dy-bundle-headless.json').read_text())
        self.assertTrue(d['headless'] and d['async_load'] and d['load_bundle'])
        self.assertEqual(len(d['arms']),12)
        rows=set()
        for a in d['arms']:
            keys=dict(a['keys']);rows.add((keys['load_bundle'],keys['async_load'],keys.get('stream_probe','start')))
            self.assertIn('load_bundle '+keys['load_bundle']+'\n',config_text(Arm(a['name'],a['kind'],a),''))
        self.assertEqual(len(rows),12)
    def test_l1_startup_has_both_controls(self):
        d=json.loads((ROOT/'tools/console/sessions/dy-bundle-l1-headless.json').read_text())
        self.assertEqual(len(d['arms']),4)
        self.assertEqual(d['initial_levels'],['Chapter1_L1_P','Chapter1_L1_Doctor_Ins'])
        self.assertTrue(all(a['levels']==d['initial_levels'] for a in d['arms']))

    def test_payload_evidence_requires_both_owner_log_rows(self):
        arm=Arm('bundle', 'headless', dict(ticks=240, keys=[['load_bundle','1']]))
        text=('scenario result ok (exit 0)\nscript error groups 0\n'
              'streaming 79 levels (0 initial), 13 loaded, 0 failed;\n'
              '240 ticks of 0.0333 s: 2400.0 ms total, 10.000 ms per tick, 11445 steps per tick\n'
              'tick ms min 1 median 2 p99 3 max 4\nmemory at end: heap used 123 B\nheap after arena 234 used 123 free 111\n'
              'streaming reads: 0 B read\n')
        package='load bundle p Level raw=100 card=50 reads=1 decode_us=10\n'
        collision='load bundle c Level raw=200 card=75 reads=1 decode_us=20\n'
        for evidence in ['',package,collision,package+collision+'BUNDLE FALLBACK package Level\n']:
            with self.assertRaises(AssertionError):headless.evaluate(arm,text+evidence,{})
        row=headless.evaluate(arm,text+package+collision,{})
        self.assertEqual(row['bundles'],[package.strip(),collision.strip()])
