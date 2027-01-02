"""Vita post-wait timing and gameplay output counters, synthetic cases."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
from display_cadence import audio_samples, parse, window


LOG = """game mode: test
render: vsync 1 display_buffers 3 maxQueuedSwaps 2
render: present_sync gpu present_log cadence (final-scene fragment sync retained)
render cadence 1,4294967294,5000000000 2,0,5000033333
render cadence 3,3,5000083333 4,3,5000083399 5,15,5000283333
render present summary count 5 errors 0 delta 0:1 1:0 2:1 3:1 4:0 5plus:1
render present dropped 0
audio cadence tick 1 us 10000 open 1 rate 48000 submitted 1600 played 0 dropped 0 shortage 0 reprime 0 queued 1600 errors 0
audio cadence tick 5 us 260000 open 1 rate 48000 submitted 8000 played 7872 dropped 128 shortage 320 reprime 4096 queued 0 errors 0
game result ok (exit 0), frames 5, 33.9 fps, pose frames animtree 5 van 0
audio out final: silence 9000000
"""


class CadenceTests(unittest.TestCase):
    def test_uses_intervals_pacing_stalls_and_vcount_rollover(self):
        frames = parse(LOG)
        audio = audio_samples(LOG, len(frames))
        result = window(frames, 1, 5, audio)
        self.assertAlmostEqual(result["callback_fps"], 4e6 / 283333, places=4)
        self.assertAlmostEqual(result["refresh_hz"], 17e6 / 283333, places=4)
        self.assertEqual(result["vblank_deltas"], {0: 1, 2: 1, 3: 1, 12: 1})
        self.assertEqual(result["p50_ms"], 33.333)
        self.assertEqual(result["p95_ms"], 199.934)
        self.assertEqual(result["worst_to_frame"], 5)
        self.assertEqual(result["over_100ms"], 1)
        self.assertEqual(result["audio"]["dropped"], 128)
        self.assertEqual(result["audio"]["padding_s"], .092)
        self.assertNotIn("audio", window(frames, 2, 4, audio))
        self.assertEqual(window(frames, 2, 3)["callback_fps"], 20.0)

    def test_rejects_bad_endpoints_and_corrupt_telemetry(self):
        for first, last in ((0, 5), (1, 6), (3, 3), (2, 1)):
            with self.subTest(first=first, last=last), self.assertRaises(ValueError):
                window(parse(LOG), first, last)
        for before, after in (("vsync 1", "vsync 0"), ("count 5", "count 4"), ("5plus:1", "5plus:0"),
                              ("dropped 0\n", "dropped 1\n"), ("errors 0 delta", "errors 1 delta"),
                              (" 3,3,", " 2,3,"), (" 3,3,", " 3,2,"), (" 2,0,", " 2,4294967293,"),
                              (" 2,0,", " 2,4294967296,"), ("5000083399", "5000083333"),
                              ("frames 5,", "frames 4,"), ("game result ok", "game result failed"),
                              ("render cadence 1,", "render cadence x,"), ("present_log cadence", "present_log deferred")):
            with self.subTest(before=before), self.assertRaises(ValueError):
                parse(LOG.replace(before, after))
        with self.assertRaises(ValueError):
            parse(LOG + LOG)

    def test_bad_audio_does_not_invalidate_display_but_cannot_be_reported(self):
        for before, after in (("open 1", "open 0"), ("errors 0", "errors -1"),
                              ("rate 48000", "rate 22050"), ("submitted 8000", "submitted 800"),
                              ("tick 5", "tick 4"), ("tick 5", "tick 1"), ("us 260000", "us 9000")):
            with self.subTest(before=before), self.assertRaises(ValueError):
                bad = LOG.replace(before, after)
                audio_samples(bad, 5)
        self.assertEqual(audio_samples("", 2), {})
        self.assertEqual(len(parse(LOG.replace("open 1", "open 0"))), 5)
