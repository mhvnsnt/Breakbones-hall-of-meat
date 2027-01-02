"""The play of a chapter counts only when it reached the end with every step done and nothing missing."""
import json
import sys
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import chapter_play  # noqa: E402

HEAD = ["frame", "checkpoint", "line", "result", "deaths", *chapter_play.CLEAN]


POOLS = "display pools: elsewhere=0 hidden=0 reloaded=0 waited=0 too_big=0 frames that lack a level=0, held=0"


class ChapterPlay(unittest.TestCase):
    def test_story_menu_orders_can_end_a_play_without_the_pause_probe(self):
        info = json.loads((ROOT / "games/mirrors-edge-sp02.json").read_text(encoding="utf-8"))["packs"]["sp02"]
        with tempfile.TemporaryDirectory() as folder, patch.dict("os.environ", BASE=folder):
            root = Path(folder)
            for enabled in (False, True):
                info["play"]["menus"] = enabled
                env, _ = chapter_play.command(info, ROOT, Path("player"), Path("data"), root, root)
                self.assertEqual(env.get("ME_ROUTE_MENUS"), str(root / "stage/out/menus") if enabled else None)
                self.assertNotIn("ME_ROUTE_HEAP", env)

    def faults(self, log=POOLS + "\n", **changed):
        last = {**dict.fromkeys(HEAD, "0"), "frame": "300", "checkpoint": "jk_lastjump", "result": "fail", "deaths": "1", **changed}
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            (out / "play.tsv").write_text("\t".join(HEAD) + "\n" + "\t".join(last[k] for k in HEAD) + "\n")
            (out / "play.log").write_text("noise\n" + log)
            return chapter_play.faults(out, "jk_lastjump")

    def test_a_death_alone_is_no_fault(self):
        self.assertEqual(self.faults(), [])

    def test_a_play_that_stopped_before_the_end_is_named(self):
        for changed in (dict(checkpoint="Gate1"), dict(line="40")):
            self.assertRegex(self.faults(**changed)[0], "the play stopped at")

    def test_the_order_to_open_the_next_chapter_is_an_end(self):
        log = "order\t290\tgo 5 map cranes_p checkpoint SP03_Start\n" + POOLS + "\n"
        self.assertEqual(self.faults(log, line="839"), [])
        self.assertRegex(self.faults(log, line="839", checkpoint="Gate1")[0], "the play stopped at")

    def test_every_count_of_faults_must_be_zero(self):
        for name in chapter_play.CLEAN:
            self.assertEqual(self.faults(**{name: "2"}), [f"{name} = 2"])

    def test_a_play_without_a_picture_counts_no_missing_draw(self):
        self.assertEqual(self.faults(missing_draws="-1"), [])
        self.assertEqual(self.faults(hull_sinks="-1"), ["hull_sinks = -1"])

    def test_a_wait_for_a_level_and_a_frame_without_one_are_red(self):
        self.assertEqual(self.faults("level wait begins\n" + POOLS + "\n"), ["the game waited 1 times for a level"])
        self.assertEqual(self.faults(POOLS.replace("waited=0", "waited=3") + "\n"), [POOLS.replace("waited=0", "waited=3")])
        for name in chapter_play.POOLS:
            self.assertEqual(len(self.faults(POOLS.replace(f"{name}=0", f"{name}=10") + "\n")), 1, name)
        self.assertEqual(self.faults(""), ["no line of the display pools"])

    def test_no_table_gives_the_last_line_of_the_log(self):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "play.log").write_text("a\nstopped here\n")
            self.assertEqual(chapter_play.faults(Path(folder), "x"), ["the play wrote no table: stopped here"])

    def test_console_limits_include_the_whole_number_and_keep_the_stick_setting(self):
        source = ("jump -6300 27112 1480 60 1.5\nclimb 1330 5490 122 60 8 straight\n"
                  "check Avenue 35 resumed\nwait 1.5\n")
        self.assertEqual(chapter_play.patient(source),
                         "jump -6300 27112 1480 60 3\nclimb 1330 5490 122 60 16 straight\n"
                         "check Avenue 70 resumed\nwait 1.5\n")

    def test_the_command_takes_the_table_of_the_package_and_twice_the_time(self):
        info = json.loads((ROOT / "games/mirrors-edge-sp02.json").read_text(encoding="utf-8"))["packs"]["sp02"]
        with tempfile.TemporaryDirectory() as folder:
            stage = Path(folder)
            (stage / "chapter.tsv").write_text("x")
            env, line = chapter_play.command(info, ROOT, Path("player"), Path("data"), stage, stage)
            self.assertEqual([str(x) for x in line[1:5]], ["--chapters", str(stage / "chapter.tsv"), "--chapter", "SP02"])
            self.assertEqual(line[-1], "Canals")
            self.assertEqual((env["ME_ROUTE_SEED"], env["ME_LEVEL_PACK"]), ("2", str(stage / "levels.vlp")))
            self.assertNotIn("ME_FORWARD_HINT", env)
            hinted, same = chapter_play.command(info, ROOT, Path("player"), Path("data"), stage, stage, forward_hint="keep_ours")
            self.assertEqual(hinted, dict(env, ME_FORWARD_HINT="keep_ours"))
            self.assertEqual(same, line)
            made = (stage / "patient.route").read_text()
        self.assertNotEqual(made, (ROOT / info["play"]["route"]).read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
