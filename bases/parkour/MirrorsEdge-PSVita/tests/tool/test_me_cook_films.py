"""A resumed offline cook must not publish a damaged or incompatible MP4."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import me_cook_films as cook

VIDEO = dict(codec_type="video", codec_name="h264", width=960, height=544, pix_fmt="yuv420p",
             duration="2.0", r_frame_rate="30/1", profile="Main", level=31, nb_frames="60", nb_read_packets="60")
AUDIO = dict(codec_type="audio", codec_name="aac", channels=2, sample_rate="48000", index=1,
             nb_frames="95", nb_read_packets="95")


class Resume(unittest.TestCase):
    def run_cook(self, old, fresh):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            source = folder / "StartupMovie.bik"
            source.touch()
            target = folder / "startupmovie.mp4"
            target.write_bytes(b"old")

            def streams(_, path, count_packets=False):
                if path == source:
                    return [VIDEO, AUDIO]
                self.assertTrue(count_packets)
                if path == target:
                    return old
                return fresh

            def encode(args, check):
                args[-1].write_bytes(b"new")

            with patch.object(sys, "argv", ["cook", work, work, "INT"]), patch.object(cook.os, "nice", create=True), \
                    patch.object(cook, "probe", streams), patch.object(cook.subprocess, "run", encode):
                cook.main()
            return target.read_bytes()

    def test_valid_cached_film_is_kept(self):
        self.assertEqual(self.run_cook([VIDEO, AUDIO], []), b"old")

    def test_invalid_cached_film_is_replaced(self):
        for old in ([], [VIDEO], [dict(VIDEO, width=1280), AUDIO], [dict(VIDEO, duration="1.0"), AUDIO],
                    [dict(VIDEO, codec_name="hevc"), AUDIO], [VIDEO, dict(AUDIO, sample_rate="44100")],
                    [dict(VIDEO, nb_read_packets="52"), AUDIO], [VIDEO, dict(AUDIO, nb_read_packets="90")]):
            with self.subTest(old=old):
                self.assertEqual(self.run_cook(old, [VIDEO, AUDIO]), b"new")

    def test_bad_new_output_is_never_published(self):
        with self.assertRaises(SystemExit):
            self.run_cook([], [VIDEO])

    def test_mp4_rational_framerate_rounding_is_accepted(self):
        cases = (
            ("80670000/2733731", "826580/28011", "91.124"),
            ("10000000/333333", "999991/33333", "2.000"),
            ("24000/1001", "23976024/1000000", "17.500"),
        )
        for src_rate, out_rate, dur in cases:
            with self.subTest(src_rate=src_rate, out_rate=out_rate):
                out = dict(VIDEO, r_frame_rate=out_rate, duration=dur)
                with patch.object(cook, "probe", return_value=[out, AUDIO]):
                    self.assertTrue(cook.usable("ffprobe", Path("x.mp4"), float(dur), cook.Fraction(src_rate), True))

    def test_real_framerate_mismatch_is_still_rejected(self):
        cases = (
            ("30/1", "30000/1001"),
            ("30/1", "2997/100"),
            ("30/1", "25/1"),
            ("30/1", "24/1"),
            ("30/1", str(cook.Fraction(30, 1) + cook.Fraction(1, 99999))),
        )
        for src_rate, out_rate in cases:
            with self.subTest(src_rate=src_rate, out_rate=out_rate):
                out = dict(VIDEO, r_frame_rate=out_rate, duration="2.0")
                with patch.object(cook, "probe", return_value=[out, AUDIO]):
                    self.assertFalse(cook.usable("ffprobe", Path("x.mp4"), 2.0, cook.Fraction(src_rate), True))
