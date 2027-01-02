"""Offline checks for the qualification receipt validator (summarize.py)."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import summarize  # noqa: E402

RUN_CONFIG = ("run config ux0:data/amr/run.cfg: ticks 240, dt 0.033333, every 0, "
              "input {}, route , start playerstart")


class InputTests(unittest.TestCase):
    def setUp(self):
        self.kit = tempfile.TemporaryDirectory()
        (Path(self.kit.name) / "expected").mkdir()
        self.saved_kit = summarize.KIT
        summarize.KIT = Path(self.kit.name)

    def tearDown(self):
        summarize.KIT = self.saved_kit
        self.kit.cleanup()

    def seal(self, text):
        (summarize.KIT / "expected" / "ee-overlap.input").write_text(text + "\n")

    def issues(self, config, device_input="forward:30-150"):
        return summarize.input_issues("ee-overlap-raw", RUN_CONFIG.format(device_input), config)

    def test_effective_input_reads_the_run_config_line(self):
        self.assertEqual(summarize.effective_input(RUN_CONFIG.format("forward:30-150")), "forward:30-150")
        self.assertIsNone(summarize.effective_input("no config line"))

    def test_overlap_config_must_name_its_input(self):
        self.seal("forward:30-150")
        self.assertIn("overlap config does not set its input", self.issues({"bitdump": "1"}))
        self.assertEqual(self.issues({"bitdump": "1", "input": "forward:30-150"}), [])

    def test_device_input_must_match_config_and_sealed_reference(self):
        self.seal("forward:30-150")
        config = {"bitdump": "1", "input": "forward:30-150"}
        self.assertEqual(self.issues(config, "forward:30-149"),
                         ["device input differs from the config",
                          "device input differs from the sealed reference input"])
        self.seal("forward:40-150")
        self.assertEqual(self.issues(config), ["device input differs from the sealed reference input"])

    def test_disabled_input_is_empty_but_requires_the_echo(self):
        self.seal("")
        for setting in ("none", "off"):
            config = {"bitdump": "1", "input": setting}
            self.assertEqual(self.issues(config, ""), [])
            self.assertIn("device input differs from the config",
                          summarize.input_issues("ee-overlap-raw", "", config))

    def test_overlap_reference_input_must_be_sealed(self):
        self.assertEqual(self.issues({"bitdump": "1", "input": "forward:30-150"}),
                         ["overlap reference input is not sealed"])


GAME_MEMORY = """memory after startup: heap used 124862808 B, accounted 90000000 B, other 34862808 B
  packages: images 0 B, tables 5164060 B, bodies 64 B, scratch 0 B
  APT1 particle images: {startup} B
  objects: 95573 (10411864 B structs, 1048576 B slots)
game frames 240 in 80.00 s
memory at end: heap used 164223640 B, accounted 95000000 B, other 69223640 B
  APT1 particle images: {end} B
  objects: 95573 (10411864 B structs, 1048576 B slots)
"""


class ParticleMemoryTests(unittest.TestCase):
    def apt_issues(self, text):
        result = summarize.assess("w1-particle-cook", text, {"mode": "game", "ticks": "240"}, {})
        return result, [issue for issue in result["issues"] if issue.startswith("APT1")]

    def test_both_labeled_reports_need_positive_apt1_bytes(self):
        result, issues = self.apt_issues(GAME_MEMORY.format(startup=3087890, end=3781713))
        self.assertEqual(issues, [])
        self.assertEqual(result["apt_resident_B"], {"after startup": 3087890, "at end": 3781713})

    def test_game_mode_without_the_report_fails(self):
        _, issues = self.apt_issues("game result ok (exit 0), frames 240, 30.0 fps\n")
        self.assertEqual(issues, ["APT1 resident bytes missing after startup",
                                  "APT1 resident bytes missing at end"])

    def test_a_zero_or_unlabeled_row_does_not_count(self):
        _, issues = self.apt_issues(GAME_MEMORY.format(startup=0, end=3781713))
        self.assertEqual(issues, ["APT1 resident bytes missing after startup"])
        _, issues = self.apt_issues("  APT1 particle images: 3087890 B\n")
        self.assertEqual(len(issues), 2)


FINAL = ("audio out final: capacity 16384 frames (32768 samples), submitted 1440000, accepted 1166272, "
         "played 1166272, dropped 273728, silence {silence}, queued 0 frames (0 samples), discarded 0, "
         "underrun grains {grains}, output errors 0\n")
CAUSES = ("audio out causes: pcm shortage grains {sg} frames {sf}, silent re-prime grains {rg} "
          "frames {rf}\n")


class AudioCauseTests(unittest.TestCase):
    def test_causes_split_the_old_totals(self):
        text = FINAL.format(silence=363584, grains=356) + CAUSES.format(sg=20, sf=19520, rg=336, rf=344064)
        split, issues = summarize.audio_out_causes(text)
        self.assertEqual(issues, [])
        self.assertEqual(split["pcm_shortage_grains"], 20)
        self.assertEqual(split["silent_reprime_grains"], 336)
        self.assertEqual(split["total_underrun_grains"], 356)

    def test_causes_that_do_not_add_up_are_rejected(self):
        text = FINAL.format(silence=363584, grains=356) + CAUSES.format(sg=20, sf=19520, rg=335, rf=344064)
        self.assertEqual(summarize.audio_out_causes(text)[1],
                         ["audio output causes do not add up to the totals"])

    def test_missing_cause_line_is_reported(self):
        self.assertEqual(summarize.audio_out_causes(FINAL.format(silence=6080, grains=14))[1],
                         ["audio output cause counters missing"])


class FightTimingTests(unittest.TestCase):
    def test_window_and_telemetry_are_retained_but_sampling_is_flagged(self):
        text = """game window ticks 40..380 tick 20.0/21.0/22.0 frame 41.0/48.0/49.0 submit 1.0/2.0/3.0 ms (p50/p95/p99); frame max 55.0 ms
game steady ticks 31..400 tick 20.0/22.0/24.0 frame 39.0/48.0/49.0 submit 1.0/2.0/3.0 ms (p50/p95/p99)
game frames 400 in 15.0 s
game render memory render_end gxm_main 11 cdram 12
native first use AnimSequence 123 0.1 ms sample
native assets retained sample
gameplay package reopens 0
"""
        cfg = {"mode": "game", "ticks": "400", "timing_window": "40-380"}
        result = summarize.assess("w1-fight-timing", text, cfg, {})
        window = result["fight"]["timing"]["fight_window"]
        self.assertEqual(window["frames"], [40, 380])
        self.assertFalse(window["gate3_pass"])
        self.assertNotIn("fight window bounds", result["issues"])
        self.assertTrue(result["fight"]["timing"]["whole_run"]["gate3_pass"])
        for prefix in ("game window ", "game frames ", "native first use ",
                       "native assets ", "gameplay package reopens "):
            self.assertTrue(any(row.startswith(prefix) for row in result["telemetry"]))
        for log, config in ((text + "heap high_water_cpp_alloc_bytes 1\n", cfg),
                            (text, dict(cfg, heap_high_water="2"))):
            flagged = summarize.assess("w1-fight-timing", log, config, {})
            self.assertIn("heap sampling on in the timing arm", flagged["issues"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
