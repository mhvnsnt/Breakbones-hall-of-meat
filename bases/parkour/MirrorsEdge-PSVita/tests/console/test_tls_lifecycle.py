from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools/console'))
from session import Arm
import headless

class Lifecycle(unittest.TestCase):
    def log(self, growth=0):
        rows=['loader TLS isolation PASS']
        for i in range(51):
            for phase in ('before','after'):
                rows += [f'heap loader-cycle-{i}-{phase} arena 200000 used {100000+i*growth} free {100000-i*growth}',
                         f'memory loader-cycle-{i}-{phase} user_free 100000 cdram_free 200000 phycont_free 300000 rc 0']
            rows += [f'loader cycle {i} payload PASS package_error  collision_error ']
        return '\n'.join(rows+['loader lifecycle PASS cycles 50 plus priming 1'])+'\n'
    def test_stable_heap_and_all_rows_are_required(self):
        arm=Arm('heap','headless',dict(ticks=240,keys=[['loader_cycles','50']]))
        self.assertEqual(headless.evaluate(arm,self.log(),{})['heap_growth_bytes'],0)
        for text in (self.log(8192),self.log().replace('rc 0','rc -1',1),self.log().replace('payload PASS','payload FAIL',1),self.log().replace('heap loader-cycle-50-after','heap missing')):
            with self.assertRaises(AssertionError): headless.evaluate(arm,text,{})
