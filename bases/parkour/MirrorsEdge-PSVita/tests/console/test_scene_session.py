import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools/console'))
import scene_session
from session import Arm
class SceneSessionTests(unittest.TestCase):
    def spec(self):return Arm('one','scene',dict(views=1,hold=300,warmup=60))
    def log(self):
        return '\n'.join(['scene view 0 frame_ms samples 240 min 1 median 2 p99 3 max 4',
          'scene view 0 interval_ms samples 239 min 1 median 2 p99 3 max 4',
          'scene view 0 counts draws 12 batches 12 triangles 100 frame_end 300',
          'scene gpu frame 299 CPU-observed notification latency',
          'render present frame 300','scene result ok'])
    def test_complete(self):self.assertTrue(scene_session.evaluate(self.spec(),self.log(),{})['normal_exit'])
    def test_reject_missing_view(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('frame_end 300','frame_end 299'),{})
    def test_reject_missing_gpu(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('CPU-observed notification latency','unavailable'),{})
    def test_reject_incomplete_samples(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('samples 240','samples 300'),{})
    def test_reject_failed_exit(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('scene result ok','scene result failed'),{})
    def test_lod_identity(self):
        spec=Arm('lod','scene',dict(views=1,hold=300,warmup=60,expect=dict(lod=1)))
        with self.assertRaises(AssertionError):scene_session.evaluate(spec,self.log(),{})
        with self.assertRaises(AssertionError):scene_session.evaluate(spec,self.log()+'\nrender: lod 0 bias 0',{})
        self.assertTrue(scene_session.evaluate(spec,self.log()+'\nrender: lod 1 bias 0',{})['normal_exit'])
    def test_bias_identity(self):
        spec=Arm('bias','scene',dict(views=1,hold=300,warmup=60,expect=dict(lod=1,lod_bias=2)))
        good=self.log()+'\nrender: lod 1 bias 2.000 clusters 1'
        self.assertTrue(scene_session.evaluate(spec,good,{})['normal_exit'])
        for bad in (self.log(),good.replace('bias 2.000','bias 0.000'),good+'\nrender: lod 1 bias 2.000'):
            with self.assertRaises(AssertionError):scene_session.evaluate(spec,bad,{})
    def test_grouping_identity(self):
        spec=Arm('group','scene',dict(views=1,hold=300,warmup=60,expect=dict(lod_merge=0,lod_index16=1,lod_merge_extent=2048)))
        good=self.log()+'\nrender: lod_merge 0 lod_index16 1 lod_merge_extent 2048.000'
        self.assertTrue(scene_session.evaluate(spec,good,{})['normal_exit'])
        for key in ('lod_merge','lod_index16','lod_merge_extent'):
            with self.assertRaises(AssertionError):scene_session.evaluate(spec,good.replace(key,'missing'),{})
    def hsr_spec(self):return Arm('hsr','scene',dict(views=1,hold=3,warmup=1,expect=dict(hsr_opaque=1)))
    def hsr_log(self):
        return self.log().replace('samples 240','samples 2').replace('samples 239','samples 1').replace('frame_end 300','frame_end 3')+'\n'+ '\n'.join([
          'render: hsr_opaque 1',
          *['render: shader '+s+' 100 B, discard no' for s in ('tex_f_opaque','tex_lit_f_post_opaque','tex_char_f_post_opaque')],
          *['scene gpu frame %d submit_to_vertex_done 1 submit_to_fragment_done 2'%i for i in range(1,4)],
          'scene view 0 vertex_latency_ms samples 2 ', 'scene view 0 fragment_latency_ms samples 2 '])
    def test_hsr_complete(self):self.assertTrue(scene_session.evaluate(self.hsr_spec(),self.hsr_log(),{})['normal_exit'])
    def test_hsr_wrong_identity(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.hsr_spec(),self.hsr_log().replace('hsr_opaque 1','hsr_opaque 0'),{})
    def test_hsr_missing_final_observation(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.hsr_spec(),self.hsr_log().replace('scene gpu frame 3 submit_to_vertex_done','lost final'),{})
    def test_hsr_discard_binary(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.hsr_spec(),self.hsr_log().replace('discard no','discard yes'),{})
if __name__=='__main__':unittest.main()
