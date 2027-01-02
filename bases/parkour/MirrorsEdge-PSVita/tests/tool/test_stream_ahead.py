"""The program that computes the stream-ahead list of a chapter, and the lists of the chapters at the console's speed."""
import argparse
import contextlib
import csv
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import stream_ahead  # noqa: E402
from flight_stream_route import patient, skipping_films  # noqa: E402

TABLE = """chapter\tT\tToy\tToy_p\t3
level\tYard\t0
level\tDoor\t0\t1
level\tHall\t1\t2
level\tSong
level\tRoof\t2
checkpoint\tstart\t0
checkpoint\tmiddle\t1
checkpoint\tlate\t1
checkpoint\ttop\t2
checkpoint\tend\t2
default\tstart
"""
FIGURES = "record instantiate 100\nreader Hall 100 0\nreader Song 10 0\nreader Roof 200 0\nmark start 0\nfree 0 1000 0\n"
# Hall is asked for at 1000, and shown at 1050. Song comes at 2000, Roof is asked for at 4000.
LOG = """0 E0 start L1 0 0 0
stream slice f1000 Hall instantiate units=1000 us=5
stream owner f1050 Hall arrival reads=0
1100 E1 middle L2 0 0 0
stream owner f1200 Yard departure reads=0
stream ahead f2000 Song begin
stream owner f2010 Song arrival reads=0
{late}stream ahead f4000 Roof begin
stream slice f4001 Roof instantiate units=1000 us=5
stream owner f4040 Roof arrival reads=0
4500 E2 top L3 0 0 0
"""


class PlanTest(unittest.TestCase):
    def plan(self, *logs, **options):
        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            (root / "table").write_text(options.pop("table", TABLE))
            (root / "figures").write_text(FIGURES)
            paths = []
            for n, log in enumerate(logs):
                paths.append(root / ("log%d" % n))
                paths[-1].write_text(log)
            args = argparse.Namespace(table=root / "table", chapter="T", figures=root / "figures", logs=paths,
                                      **{"spare": 1.0, "reserve": 0, "door": [], **options})
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                stream_ahead.plan(args)
        return dict(reversed(line.split()[:2]) for line in out.getvalue().splitlines() if line[0] != "#")

    def test_restore_with_only_the_persistent_map(self):
        # A restore with no streamed level can still be named by a checkpoint.
        table = TABLE.replace("Toy_p\t3", "Toy_p\t4").replace("late\t1", "late\t3")
        self.assertEqual(self.plan(LOG.format(late=""), table=table), self.plan(LOG.format(late="")))
        # No trigger from the earlier rooms survives that restore.
        plan = self.plan(LOG.format(late="3000 E3 late L2 0 0 0\n"), table=table)
        self.assertNotIn("Roof", plan)

    def test_latest_trigger_that_leaves_the_time(self):
        plan = self.plan(LOG.format(late=""))
        self.assertEqual(plan["Hall"], "Yard")  # the first of those there from the start
        self.assertEqual(plan["Roof"], "Song")
        # Slower than that, and Song comes too late.
        self.assertEqual(self.plan(LOG.format(late=""), spare=8.0)["Roof"], "Hall")

    def test_respawn_keeps_the_trigger(self):
        # A respawn at a checkpoint after Song brings neither Song nor Roof back.
        plan = self.plan(LOG.format(late="3000 E1 late L2 0 0 0\n"))
        self.assertEqual(plan["Roof"], "Hall")

    def test_levels_behind_a_shut_door_are_needed_at_once(self):
        # The checkpoint in the lift comes before the request for the levels behind its door.
        lift = LOG.format(late="3990 E2 top L3 0 0 0\n") + "5500 E2 end L4 0 0 0\n"
        self.assertEqual(self.plan(lift, spare=7.0)["Roof"], "Song")
        self.assertEqual(self.plan(lift, spare=7.0, door=["top"])["Roof"], "Hall")

    def test_trigger_holds_on_every_route(self):
        plan = self.plan(LOG.format(late=""), LOG.format(late="stream owner f3000 Song departure reads=0\n"))
        self.assertEqual(plan["Roof"], "Hall")

    def test_estimate_covers_the_measured_levels(self):
        points = [(size, 20 + 3 * size) for size in range(1, 41)] + [(5, 400)]
        start, slope = stream_ahead.cover(points)
        self.assertGreaterEqual(sum(start + slope * size >= ticks - 1e-9 for size, ticks in points), 0.9 * len(points))
        self.assertLess(start + slope * 40, 200)

    def test_skipping_route(self):
        self.assertEqual(skipping_films("check A 5\n#skip event film 9\nwait 14\nrun 1 2 3 4 5\n"),
                         "check A 5\nevent film 9\nskip\nrun 1 2 3 4 5\n")
        with self.assertRaises(ValueError):
            skipping_films("check A 5\n")


class SprintTest(unittest.TestCase):
    def hints(self, chapter):
        path = ROOT / "tools/routes" / (chapter + ".stream-ahead.txt")
        hints = {}
        for row in path.read_text(encoding="utf-8").splitlines():
            if row and not row.startswith("#"):
                trigger, target, *flags = row.split()
                self.assertNotIn(target, hints)
                hints[target] = (trigger, flags)
        return hints

    def test_conveyor_hall_is_read_before_the_chute(self):
        hints = self.hints("factory")
        # The hall and the connector are requested together. Neither can trigger the other.
        for level in ("Factory_Facto", "Factory_Facto-Arena_Slc", "Factory_Facto-Arena_Spt",
                      "Factory_Facto-Arena_Aud", "Factory_Facto-Arena_Slc_Lgts"):
            with self.subTest(level=level):
                self.assertIn(level, hints)
                self.assertIn(hints[level][0], {"Factory_Lbay-Facto_Slc", "Factory_Lbay-Facto_Slc_Lgts"})

    def test_arena_script_rechecks_the_voice_provider(self):
        self.assertIn("refresh", self.hints("factory")["Factory_Arena_Spt"][1])

    def test_mill_group_is_prepared_while_the_roof_is_visible(self):
        hints = self.hints("shard")
        # The five Mill levels in Scraper_p volume 875. The connector to Main
        # and the lights still wait for the corresponding visible Mill levels.
        for level in ("Scraper_Mill", "Scraper_Mill_Art", "Scraper_Mill_Aud", "Scraper_Mill_Spt", "Scraper_Mill_Bac"):
            with self.subTest(level=level):
                self.assertEqual(hints[level], ("Scraper_Roof-Mill_Aud", ["paced"]))

    def test_helipad_does_not_depend_on_its_own_lights_or_the_departing_background(self):
        hints = self.hints("shard")
        # The music survives the server room restore and remains through the request.
        for level in ("Scraper_Heli_Art", "Scraper_Heli_Aud", "Scraper_Heli_Bac"):
            with self.subTest(level=level):
                self.assertEqual(hints[level][0], "Scraper_SB02_Mus")

    def test_stormdrain_leaves_the_gate_and_roof_lift_without_a_timer(self):
        route = ROOT / "tools/routes/jacknife.route"
        steps = [line.split() for line in route.read_text(encoding="utf-8").splitlines()
                 if line and not line.startswith("#")]
        for checkpoint, action in (("Gate1", "run"), ("Sluice_Out_RoofUp", "near")):
            with self.subTest(checkpoint=checkpoint):
                at = next(i for i, step in enumerate(steps) if step[:2] == ["check", checkpoint])
                self.assertEqual(steps[at + 1][0], action)

    def test_mall_keeps_the_visit_open_for_the_first_background(self):
        self.assertIn("resume", self.hints("mall")["Mall_Mall_Bac"][1])

    def test_the_route_keeps_running_across_the_load(self):
        for chapter, start, end in (("mall", "-46250 10350", "-47100 10300"),
                                    ("heat", "37660 -2370", "37750 -2300"),
                                    ("factory", "3290 -2220", "2750 -2210"),
                                    ("factory", "-570 5830", "-1010 5830"),
                                    ("shard", "-8060 2820", "-7640 2820")):
            with self.subTest(chapter=chapter, start=start):
                route = ROOT / "tools/routes" / (chapter + ".route")
                steps = [" ".join(row.split()[:3]) for row in route.read_text(encoding="utf-8").splitlines()
                         if row and not row.startswith("#")]
                self.assertEqual(steps[steps.index("run " + start) + 1], "run " + end)

    def test_the_last_stairwell_of_kate_has_no_fixed_stop(self):
        # The levels of the mall are there before this checkpoint. She must not wait for one on the way down.
        steps = [row.split() for row in (ROOT / "tools/routes/kate.route").read_text(encoding="utf-8").splitlines()
                 if row and not row.startswith("#")]
        down = steps[steps.index(["check", "Atrium_soft_cp", "5"]):]
        self.assertGreater(len(down), 5)
        self.assertNotIn("wait", [step[0] for step in down])


class ConsoleSpeed:
    """The committed route and list of a chapter: chapter, routes, first and last checkpoint.

    held: the checkpoints at which the story is known to wait for a level, for each speed.
    twice: the levels known to be read twice, and in time, with the reason."""
    held = {"console": [], "slower": []}
    twice = set()

    def test_no_level_wait_at_the_console_speed(self):
        """Watching and skipping the films, at the computed speed of the console and 30 % below it."""
        need = ("ME_PLAYER_EXE", "ME_CAMPAIGN_DATA_ROOT", "ME_STORY_STAGE", "ME_STORY_TABLE")
        if not all(os.environ.get(key) for key in need):
            self.skipTest("needs " + ", ".join(need))
        player, data, story, table = (os.environ[key] for key in need)
        routes = ROOT / "tools/routes"
        figures = (routes / (self.routes + ".console-stream.txt")).read_text(encoding="utf-8")
        route = (routes / (self.routes + ".route")).read_text(encoding="utf-8")

        def slower(line):
            kind, *cells = line.split()
            if kind == "record":
                cells[1] = str(float(cells[1]) * 1.3)
            elif kind == "reader":
                cells[1:] = [str(round(int(cell) * 1.3)) for cell in cells[1:]]
            return " ".join([kind, *cells])

        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            stage, original = root / "story" / self.chapter.lower(), Path(story).resolve() / self.chapter.lower()
            (stage / "E0").mkdir(parents=True)
            (root / "story/plain").symlink_to(original.parent / "plain", target_is_directory=True)
            for source, target in ((original, stage), (original / "E0", stage / "E0")):
                for path in source.iterdir():
                    if path.name not in ("E0", "stream-ahead.txt"):
                        (target / path.name).symlink_to(path.resolve(), target_is_directory=path.is_dir())
            (stage / "E0/stream-ahead.txt").write_text(
                (routes / (self.routes + ".stream-ahead.txt")).read_text(encoding="utf-8"), encoding="utf-8")
            (root / "console.txt").write_text(figures, encoding="utf-8")
            (root / "slower.txt").write_text("\n".join(map(slower, figures.splitlines())), encoding="utf-8")
            (root / "watch.route").write_text(patient(route), encoding="utf-8")
            (root / "skip.route").write_text(patient(skipping_films(route)), encoding="utf-8")

            for speed in ("console", "slower"):
                runs = {}
                for way in ("watch", "skip"):
                    env = dict(os.environ, AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1", ME_ROUTE_SEED="2",
                               ME_STREAM_CONSOLE=str(root / (speed + ".txt")))
                    with (root / (way + ".log")).open("w", encoding="utf-8") as log:
                        runs[way] = subprocess.Popen([player, "--chapters", table, "--chapter", self.chapter, data, stage,
                                                      root / (way + ".route"), root / (way + ".tsv"), self.first],
                                                     env=env, stdout=log, stderr=log)
                for way, run in runs.items():
                    run.wait(timeout=600)
                    log = (root / (way + ".log")).read_text(encoding="utf-8", errors="replace")
                    with self.subTest(speed=speed, way=way):
                        with (root / (way + ".tsv")).open(encoding="utf-8") as file:
                            last = list(csv.DictReader(file, delimiter="\t"))[-1]
                        # Line 0: every step is done.
                        self.assertEqual((last["checkpoint"], last["line"]), (self.last, "0"), log[-500:])
                        self.assertIn("stream ahead ", log)
                        self.assertEqual(re.findall(r"level wait begins .* checkpoint=(\S+)", log), self.held[speed])
                        # Frame 0 is a restart from a checkpoint.
                        again = re.findall(r"^stream ahead f([1-9]\d*) (\S+) discard=(.*)", log, re.M)
                        self.assertLessEqual({(level, why) for _, level, why in again}, self.twice)


class JacknifeTest(ConsoleSpeed, unittest.TestCase):
    chapter, routes, first, last = "SP02", "jacknife", "Canals", "jk_lastjump"
    twice = {("Stormdrain_StdE_Lgts", "left trigger"), ("Stormdrain_boss_Slc_spt", "changed provider")}


class HeatTest(ConsoleSpeed, unittest.TestCase):
    chapter, routes, first, last = "SP03", "heat", "SP03_Start", "SP03_Plaza_04"
    held = {"console": [], "slower": ["First_sluice"]}  # 26 ticks


if __name__ == "__main__":
    unittest.main()
