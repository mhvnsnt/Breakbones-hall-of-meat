#!/usr/bin/env python3
"""Tests for tools/console/logparse.py against real log excerpts (att9-att14).

The fixtures are small excerpts of the session logs, never game data.  Each
test states one of the two rules the module exists for: a known line may grow a
suffix, and an unknown line is reported rather than fatal.
"""

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(REPO / "tools" / "console"))

import logparse  # noqa: E402

FIX = HERE / "fixtures"


def read(name):
    return (FIX / name).read_text()


class FixtureTest(unittest.TestCase):
    def test_att9_clean_excerpt_parses_completely(self):
        p = logparse.parse_log(read("att9-clean.txt"))
        self.assertEqual(p.unknown, [])
        self.assertTrue(p.has("banner"))
        self.assertTrue(p.has("result"))
        self.assertTrue(p.has("npc_skin"))
        self.assertTrue(p.has("mix"))
        # att9 predates CE's merged dispatch and silent-voice line: the parser
        # reports them absent, and no caller may treat that as a parse failure.
        self.assertFalse(p.has("skin_split"))
        self.assertFalse(p.has("mix_voices"))
        self.assertEqual(p.npc["skin"]["rows"], 8)
        self.assertEqual(p.npc["skin"]["lanes"], 3)
        # BY's suffix is parsed into its own fields, never required.
        self.assertEqual(p.npc["skin"]["normal_word_on"], 1061)
        self.assertEqual(p.npc["skin"]["normal_word_of"], 2095)

    def test_att11_gpu_window_lines(self):
        p = logparse.parse_log(read("att11-gpu-window.txt"))
        self.assertEqual(p.unknown, [])
        self.assertEqual(len(p.gpu["windows"]), 3)
        summary = p.gpu["summary"]
        self.assertEqual((summary["from"], summary["to"]), (1, 900))
        self.assertAlmostEqual(summary["submit_to_fragment_done_median"], 27.74)
        # att11 has the vertex-done series att13 does not report; both parse.
        self.assertIn("submit_to_vertex_done_median", summary)

    def test_att12_head_parses_the_startup_identity(self):
        p = logparse.parse_log(read("att12-post-head.txt"))
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.scale["scale"], 0.85)
        self.assertEqual(p.scale["target"], [816, 462])
        self.assertEqual(p.read_window["bytes"], 16384)
        self.assertEqual(p.shaders["tex_lit_f_post"]["bytes"], 872)
        self.assertEqual(p.shaders["grade_post_f"]["bytes"], 424)

    def test_att13_tail_parses_the_exit_lines(self):
        p = logparse.parse_log(read("att13-post-tail.txt"))
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.result["frames"], 900)
        self.assertEqual(p.result["pose_van"], 0)
        self.assertIn("route_reached", [r.name for r in p.records])
        self.assertTrue(p.has("autoexit"))

    def test_att14_head_reports_the_audit_controls(self):
        p = logparse.parse_log(read("att14-normal-head.txt"))
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.audit["mode"], "normal")
        self.assertEqual(p.audit["scene_cull"], 1)
        self.assertEqual(p.audit["scene_cull_flip"], 0)
        self.assertEqual(p.grade_mode, "post")

    def test_att14_tail_has_the_measured_series(self):
        p = logparse.parse_log(read("att14-normal-tail.txt"))
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.summary["frames"], 900)
        self.assertEqual(len(p.windows), 3)
        self.assertEqual(p.windows[1]["from"], 301)
        self.assertEqual(p.npc["skin"]["frames"], 900)
        self.assertAlmostEqual(p.audio["voices"]["silent_pct"], 90.3)

    def test_the_five_session_logs_parse_with_no_unknown_lines(self):
        """The real logs are the regression: if the parser cannot name a line
        the device really printed, the fixture is not the only thing wrong."""
        import os
        base = Path(os.environ.get("AMR_DATA", REPO.parent / "amr-data"))
        logs = [base / "console-att9-3d2fa10/clean.log",
                base / "console-att11-7678a30/a_default.log",
                base / "console-att12-bc00ca6/post_085.log",
                base / "console-att13-49cc16e/post_085.log",
                base / "console-att14-17a25d2/normal.log"]
        seen = 0
        for path in logs:
            if not path.exists():
                continue  # the session directory is not part of the repo
            p = logparse.parse_log(path.read_text(errors="replace"))
            self.assertEqual(p.unknown, [], "%s: %r" % (path.name, p.unknown[:3]))
            self.assertEqual(len(p.bit_rows), 900)
            self.assertEqual(p.result["frames"], 900)
            self.assertGreater(len(p.extras), 0)  # suffixes are normal
            seen += 1
        if seen == 0:
            self.skipTest("the session logs are not on this host")


class ToleranceTest(unittest.TestCase):
    def test_the_scene_mip_chain_lines_parse(self):
        """CK's lines: the chain upload totals, the policy line and the textures
        line that now ends with the filter state.  Both the chain and the
        base-only A/B form parse, and neither is unknown."""
        mips = ("render: scene_mips 1 (stored level chains; 0 keeps base levels, "
                "filter off)\n"
                "render: textures 57 loaded, 13988736 B levels, 14155776 B arena, "
                "0 missing, mip filter on\n"
                "render: scene texture chain 282 levels, 13988736 B uploaded, "
                "12591104 B base, 13996000 B containers, 1 base-level\n")
        p = logparse.parse_log(mips)
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.scene_mips["value"], 1)
        self.assertEqual(p.textures["loaded"], 57)
        self.assertEqual(p.textures["base_bytes"], 13988736)
        self.assertEqual(p.textures["mip_filter"], "on")
        self.assertEqual(p.scene_chain["levels"], 282)
        self.assertEqual(p.scene_chain["uploaded_bytes"], 13988736)
        self.assertEqual(p.scene_chain["base_only"], 1)
        base = ("render: scene_mips 0 (stored level chains; 0 keeps base levels, "
                "filter off)\n"
                "render bisect scene_mips 0 (base levels, mip filter off)\n"
                "render: textures 57 loaded, 12591104 B levels, 14155776 B arena, "
                "0 missing, mip filter off\n"
                "render: scene texture chain 57 levels, 12591104 B uploaded, "
                "12591104 B base, 13996000 B containers, 57 base-level\n")
        q = logparse.parse_log(base)
        self.assertEqual(q.unknown, [])
        self.assertEqual(q.scene_mips["value"], 0)
        self.assertEqual(q.textures["mip_filter"], "off")
        self.assertEqual(q.bisect, {"scene_mips": "0"})
        self.assertEqual(q.scene_chain["base_only"], 57)

    def test_a_pre_ck_textures_line_still_parses(self):
        """The att14 format, with no filter suffix: a chain line is reported
        absent, never as an unknown line."""
        p = logparse.parse_log(
            "render: textures 57 loaded, 2551632 B base levels, 8388608 B arena, "
            "0 missing\n")
        self.assertEqual(p.unknown, [])
        self.assertEqual(p.textures["loaded"], 57)
        self.assertNotIn("mip_filter", p.textures)
        self.assertIsNone(p.scene_mips)
        self.assertIsNone(p.scene_chain)

    def test_a_new_suffix_on_a_known_line_is_reported_not_rejected(self):
        line = ("game npc skin: 900 frames, skinned/frame 2.33 (median 2, min 0, "
                "max 5), culled/frame 5.41 (median 6, max 8), 8 rows, 3 lanes; "
                "normal word on 1061 of 2095 row-frames; a brand new suffix "
                "the driver has never seen")
        p = logparse.parse_log(line + "\n")
        self.assertEqual(p.unknown, [])
        # The suffix is either captured by the line's own optional tail or by
        # the generic one; both mean the line was understood.
        self.assertEqual(p.npc["skin"]["rows"], 8)
        self.assertIn("brand new suffix", p.npc["skin"]["suffix"]
                      or "".join(e.extra for e in p.extras))

    def test_the_suffix_is_tolerated_on_every_structured_family(self):
        cases = {
            "render: render_audit normal scene_cull 1 scene_cull_flip 0": "audit",
            "render: grade_mode post": "grade_mode",
            "render: shader tex_lit_f_post 872 B, discard yes": "shader",
            "render: textures 57 loaded, 2551632 B base levels, 8388608 B arena, "
            "0 missing": "textures",
            "package read window 16384 B, block 4096 B (default)": "read_window",
            "game result ok (exit 0), frames 900, 56.0 fps, pose frames animtree "
            "900 van 0": "result",
        }
        for line, family in cases.items():
            for tail in ("", " ; later", " (new)"):
                p = logparse.parse_log(line + tail + "\n")
                self.assertEqual(p.unknown, [], line + tail)
                self.assertTrue(p.has(family), (line, tail, p.records))
                if tail:
                    self.assertEqual(len(p.extras), 1)

    def test_an_unknown_line_is_reported_and_later_lines_still_parse(self):
        text = ("render: brand new diagnostic 1 2 3\n"
                "game result ok (exit 0), frames 900, 56.0 fps, pose frames "
                "animtree 900 van 0\n")
        p = logparse.parse_log(text)
        self.assertEqual(len(p.unknown), 1)
        self.assertIn("brand new diagnostic", p.unknown[0])
        self.assertEqual(p.result["frames"], 900)

    def test_an_empty_log_returns_empty_views(self):
        p = logparse.parse_log("")
        self.assertEqual(p.unknown, [])
        self.assertIsNone(p.summary)
        self.assertIsNone(p.result)
        self.assertIsNone(p.scale)
        self.assertEqual(p.gpu, {"windows": [], "summary": None})
        self.assertEqual(p.bit_rows, [])


if __name__ == "__main__":
    unittest.main()
