"""The night gate on small made-up tables: each fault is red for its own reason, and a clean sample is green."""
import hashlib
import json
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/pc_oracle")]
import manifest  # noqa: E402
from gates import scenes  # noqa: E402

GAME = {"night": {
    "scenes": [{"name": "fight", "chapter": "C1", "route": "still.route", "pc": "Map.Start", "seconds": 10,
                "classes": ["Bot"], "questions": ["turns", "spins", "still", "moves"]}],
    "films": [{"name": "film", "chapter": "C1", "from": "Lift", "film": "Pack.Film_1", "skip": "skip.route", "watch": "watch.route"}]}}
STILL, FIRE = "Idle", "standfire"


def table(turn=0, born=0., seconds=20, rounds=None, bots=2, clip=FIRE, step=100, start=0.):
    """A player who stands still and bots that walk along x and turn `turn` units in each row, six rows per second."""
    out = [] if rounds is None else ["S\t0\t-\t-\t0"]
    for i in range(int(seconds * 6)):
        at = start + i / 6
        out.append(f"T\t{i}\t{i}\t{at:.3f}\t0\t0\t0\t0\t0")
        for b in range(bots):
            if at - start >= born:
                out.append(f"A\t{i}\t{b}\tBot\tBot_{b}\t0\t1\t1\t{i * step / 6:.1f}\t{b * 500}\t0\t0\t{i * turn % 65536}\t0\t0\t0\t0\t{clip}\tFight\t-")
        if rounds and i == 30:
            out.append(f"S\t{i}\tBot\tBot_0\t{rounds}")
    return "\n".join(out) + "\n"


def log(*rows):
    return "".join(f"device f={f} ev={ev} id={i} quad=- grid=- nomat=0\n" for f, ev, i in rows)


SKIP = [(10, "skip_input", "-"), (10, "matinee_seek", "Pack.Film_1"), (11, "matinee_completed", "Pack.Film_1")]
WATCH = [(400, "matinee_completed", "Pack.Film_1")]


class Night(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.run_dir, self.pc, self.src = (self.dir / n for n in ("run", "pc", "src"))
        for d in (self.run_dir, self.pc, self.src):
            d.mkdir()
        for name in ("still", "skip", "watch"):
            (self.src / f"{name}.route").write_text(name)
        (self.pc / "Map.Start.census.tsv").write_text(table(turn=20))
        self.manifest(self.pc / "Map.Start.census.tsv")
        self.scene(table(turn=20, rounds=9))
        self.film("skip", SKIP)
        self.film("watch", WATCH)

    def manifest(self, path, **changes):
        m = {"files": {path.name: hashlib.sha256(path.read_bytes()).hexdigest()}, "exe": "a" * 64, "movies": "b" * 64,
             "startup_movies": True, "sound": True, "physx": True, "physx_view": {"on": "1", "off": "2"}, "hz": 30}
        m.update(changes)
        (path.parent / "Map.Start.manifest.json").write_text(json.dumps(m))

    def stamp(self, name, way, **changes):
        row = dict(commit="c1", cook="k1", program="p", route=scenes.text_hash(self.src / f"{way}.route"))
        row.update(changes)
        (self.run_dir / f"{name}.stamp.json").write_text(json.dumps(row))

    def scene(self, text, **changes):
        (self.run_dir / "fight.census.tsv").write_text(text)
        self.stamp("fight", "still", **changes)

    def film(self, way, rows, **changes):
        (self.run_dir / f"film-{way}.events").write_text(log(*rows))
        self.stamp(f"film-{way}", way, **changes)

    def check(self):
        return scenes.check(GAME, self.run_dir, self.pc, "c1", "k1", self.src, [self.pc])

    def reds(self):
        return {code: sorted(items) for code, items in self.check().reds.items()}

    def test_clean_night_is_green(self):
        v = self.check()
        self.assertEqual((v.reds, v.greys, v.greens), ({}, {}, {"scene": 1, "film-skip": 1, "film-watch": 1}))

    def test_policemen_that_turn_too_much(self):
        self.scene(table(turn=900, rounds=9))
        self.assertEqual(self.reds(), {"scene-turns": ["fight/Bot_0", "fight/Bot_1"]})

    def test_actor_that_never_turns(self):
        (self.pc / "Map.Start.census.tsv").write_text(table(turn=200))
        self.scene(table(turn=0, rounds=9))
        self.assertIn("scene-turns", self.reds())

    def test_no_round_and_fewer_actors(self):
        self.scene(table(turn=20, rounds=0, bots=1))
        self.assertEqual(self.reds(), {"scene-never-fires": ["fight/Bot"], "scene-fewer": ["fight/Bot"]})

    def hits(self, *pc, ours=()):
        """Both halves with the hits on the player: (time, health after it), and who fired for ours."""
        rows, health, left = ["frame,dt,health"], 100, dict((round(t * 6), h) for t, h in pc)
        for i in range(120):
            health = left.get(i, health)
            rows.append(f"{i},{1 / 6},{health}")
        (self.pc / "Map.Start.csv").write_text("\n".join(rows))
        self.scene(table(turn=20, rounds=9) + "H\t0\t0.000\t100\t-\t-\n" + "".join(f"H\t0\t{t:.3f}\t{h}\tBot\t{by}\n" for t, h, by in ours))
        return self.reds()

    def test_same_death_is_green(self):
        # No pawn of these tables is a Pawn by class, so any shooter is right.
        self.assertEqual(self.hits((11, 40), (12, -5), ours=((11.5, 40, "Bot_0"), (13, -5, "Bot_1"))), {})
        self.assertEqual(self.hits(), {})

    def test_death_at_another_time_by_other_damage(self):
        self.assertEqual(self.hits((11, 40), (12, -5), ours=((11, 40, "Bot_0"), (15, -20, "Bot_0"))),
                         {"scene-death": ["fight/player"]})
        self.assertEqual(self.hits((11, 40), (12, -20)), {"scene-first-hit": ["fight/player"], "scene-death": ["fight/player"]})
        self.assertEqual(self.hits(ours=((3, 60, "Bot_0"),)), {"scene-first-hit": ["fight/player"]})

    def test_shooter(self):
        a, b, heli = ("BotPawn", "BotPawn_0"), ("BotPawn", "BotPawn_1"), ("HeliPawn", "HeliPawn_0")
        judge = lambda theirs, ours: [c for c, *_ in scenes.judge_hits([scenes.Hit(9, 100, 0, theirs)], [scenes.Hit(9, 100, 0, {ours})])]  # noqa: E731
        self.assertEqual((judge({a}, a), judge({a}, b), judge({a, heli}, b), judge({a, b}, heli), judge(set(), heli)), ([], [], [], ["scene-shooter"], []))

    def test_damage_of_a_hit(self):
        a, heli = ("BotPawn", "BotPawn_0"), ("HeliPawn", "HeliPawn_0")
        hits = lambda *rows: [scenes.Hit(9, loss, 50, by) for loss, by in rows]  # noqa: E731
        pc = hits((18, {heli}), (17, {a, heli}))
        self.assertEqual(scenes.judge_hits(pc, hits((18, {heli}), (17, {a}))), [])
        self.assertEqual([r[:2] for r in scenes.judge_hits(pc, hits((25, {heli}), (17, {a})))], [("scene-damage", "HeliPawn")])

    def test_draws_of_a_fight(self):
        bot = {("BotPawn", "BotPawn_0")}
        fight = lambda first, end, by=bot: [scenes.Hit(first, 60, 40, by), scenes.Hit(end, 60, -20, by)]  # noqa: E731
        ours = [fight(13 + i / 4, 16 + i / 4) for i in range(8)]
        judge = lambda pc, mine=ours: [c for c, *_ in scenes.judge_draws(pc, mine)]  # noqa: E731
        self.assertEqual(judge([fight(13.5, 17)]), [])
        self.assertEqual(judge([fight(11, 17)]), ["scene-first-hit"])       # the PC outside our spread
        self.assertEqual(judge([fight(13.5, 17), []]), [])                   # two are too few to judge ours by
        self.assertEqual(judge([[], [], fight(13.5, 17)]), ["scene-first-hit", "scene-death"])
        pc = [fight(13 + i / 50, 17 + i / 50) for i in range(8)]
        self.assertEqual(judge(pc), ["scene-first-hit", "scene-death"])     # ours wider than a PC that repeats itself
        self.assertEqual(judge(ours), [])
        heli = {("HeliPawn", "HeliPawn_0")}
        self.assertEqual(judge([fight(13.5, 17, heli)]), ["scene-shooter"])
        self.assertEqual(judge([fight(13.5, 17, heli), fight(13.5, 17)]), [])

    def test_a_scene_with_seeds(self):
        scene = dict(GAME["night"]["scenes"][0], seeds=3)
        game = {"night": dict(GAME["night"], scenes=[scene])}
        self.assertEqual([p[0] for p in scenes.plays(game)][:3], ["fight", "fight.seed2", "fight.seed3"])
        self.hits((12, -5))
        for name, at in (("fight", 11), ("fight.seed2", 10.5), ("fight.seed3", 14)):
            (self.run_dir / f"{name}.census.tsv").write_text(table(turn=20, rounds=9) + f"H\t0\t0.000\t100\t-\t-\nH\t0\t{at:.3f}\t-5\tBot\tBot_0\n")
            self.stamp(name, "still")
        check = lambda: scenes.check(game, self.run_dir, self.pc, "c1", "k1", self.src)  # noqa: E731
        self.manifest(self.pc / "Map.Start.census.tsv")
        self.assertEqual((check().reds, check().greys), ({}, {}))
        (self.run_dir / "fight.seed3.stamp.json").unlink()
        self.assertEqual(check().greys["fixture-only"], {"fight": "fight.seed3: no stamp"})

    def test_old_collision_is_grey(self):
        (self.run_dir / "fight.log").write_text("alc3.sources /stage/E0 invalid or stale expected=1 found=2 slow reads\n")
        v = self.check()
        self.assertEqual((v.reds, list(v.greys["fixture-only"]), v.greens.get("scene")), ({}, ["fight"], None))

    def test_what_happens_after_a_death_does_not_count(self):
        calm, wild = table(turn=20, rounds=9), table(turn=9000)
        late = "".join(line + "\n" for line in wild.splitlines() if int(line.split("\t")[1]) > 73)
        early = "".join(line + "\n" for line in calm.splitlines() if int(line.split("\t")[1]) <= 73)
        self.hits((12, -5))
        self.scene(early + late + "H\t0\t0.000\t100\t-\t-\nH\t0\t12.000\t-5\tBot\tBot_0\n")
        self.assertEqual(self.reds(), {})

    def test_table_without_hits_is_not_green(self):
        self.hits((12, -5))
        self.scene(table(turn=20, rounds=9))
        self.assertEqual(self.check().greys["fixture-only"], {"fight": "our table does not count the hits on the player"})

    def test_table_without_rounds_is_not_green(self):
        self.scene(table(turn=20))
        v = self.check()
        self.assertEqual(list(v.greys["fixture-only"]), ["fight"])
        self.assertNotIn("scene", v.greens)

    def test_encounter_absent_or_short_or_old_is_grey(self):
        for text, change in ((table(rounds=9, bots=0), {}), (table(turn=20, rounds=9, born=15), {}), (table(turn=20, rounds=9), {"commit": "old"}),
                             (table(turn=20, rounds=9), {"cook": "old"}), (table(turn=20, rounds=9), {"route": "old"})):
            self.scene(text, **change)
            v = self.check()
            self.assertEqual(list(v.greys["fixture-only"]), ["fight"], change)
            self.assertNotIn("scene", v.greens)
            self.assertEqual(v.reds, {})
        (self.run_dir / "fight.census.tsv").unlink()
        self.assertEqual(self.check().greys["fixture-only"]["fight"], "no table")

    def test_old_table_still_shows_its_fault(self):
        self.scene(table(turn=900), commit="old")
        v = self.check()
        self.assertIn("scene-turns", v.reds)
        self.assertIn("fixture-only", v.greys)

    def test_place_of_birth_before_the_first_row_of_the_pc_does_not_count(self):
        (self.pc / "Map.Start.census.tsv").write_text(table(turn=20, start=2))
        self.manifest(self.pc / "Map.Start.census.tsv")
        spin = table(turn=9000, seconds=2)
        self.scene("S\t0\t-\t-\t0\n" + spin + table(turn=20, rounds=9, start=2))
        self.assertEqual(self.reds(), {})

    def test_equal_to_a_refused_recording_is_grey(self):
        (self.pc / "Map.Start.manifest.json").unlink()
        v = self.check()
        self.assertEqual((v.reds, list(v.greys)), ({}, ["pc-refused"]))

    def test_seek_and_completion_swapped(self):
        self.film("skip", [SKIP[0], (10, "matinee_completed", "Pack.Film_1"), (11, "matinee_seek", "Pack.Film_1")])
        self.assertEqual(self.reds(), {"skip-order": ["film-skip"]})

    def test_skip_cell(self):
        for rows, code in ((WATCH, "skip-cell-not-run"), ([SKIP[0], SKIP[2]], "skip-without-seek"), (SKIP[:2], "skip-order"),
                           ([SKIP[1], SKIP[2], (12, "skip_input", "-")], "skip-without-seek"),
                           ([SKIP[0], (10, "matinee_seek", "Pack.Other"), SKIP[2]], "skip-without-seek"),
                           ([SKIP[0], SKIP[1], (300, "matinee_completed", "Pack.Film_1")], "skip-order"),
                           (SKIP + [(12, "trace_full", "-")], "log-cut")):
            self.film("skip", rows)
            self.assertEqual(self.reds(), {code: ["film-skip"]}, rows)

    def test_watch_only_night(self):
        (self.run_dir / "film-skip.events").unlink()
        self.assertEqual(self.reds(), {"skip-cell-not-run": ["film-skip"]})

    def test_watch_cell(self):
        for rows, code in (([], "watch-cell-not-run"), (SKIP[1:], "watch-has-seek"), (SKIP, "watch-has-input")):
            self.film("watch", rows)
            self.assertEqual(self.reds(), {code: ["film-watch"]}, rows)
        self.film("watch", WATCH, commit="old")
        self.assertEqual(self.reds(), {"watch-cell-not-run": ["film-watch"]})

    def test_markers_of_the_program_are_read_in_any_spelling(self):
        path = self.run_dir / "film-skip.events"
        path.write_text("device f=10 ev=skip input id=- quad=- grid=- nomat=0\ndevice f=10 ev=Matinee seek id=Pack.Film_1 quad=1,1,1,1 grid=1,2 nomat=0\n"
                        "voice f=10 cue=a speaker=b energy=1\ndevice f=11 ev=Matinee-Completed id=Pack.Film_1\n")
        self.assertEqual(self.reds(), {})

    def test_recordings(self):
        path = self.pc / "Map.Start.census.tsv"
        for change, word in (({"sound": False}, "sound off"), ({"startup_movies": False}, "films"), ({"movies": None}, "Movies"), ({"physx": False}, "PhysX off"),
                             ({"physx_view": {"on": "1", "off": "1"}}, "view"), ({"hz": None}, "rate"), ({"exe": ""}, "program"), ({"files": {}}, "another")):
            self.manifest(path, **change)
            self.assertIn(word, scenes.refusal(path))
        (self.pc / "Map.Start.manifest.json").unlink()
        (self.pc / "Map.Start.log").write_text("appCmdLine '' -> 'Map'")
        (self.pc / "other.log").write_text("a build")
        (self.pc / "other.csv").write_text("")
        self.assertEqual(self.check().greys["recording-refused"], {"Map.Start.census.tsv": "no manifest"})


class Manifest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        movies = self.dir / "game/TdGame/Movies"
        movies.mkdir(parents=True)
        (movies / "a.bik").write_bytes(b"film")
        (self.dir / "t.tape").write_text("shot")

    def record(self, name, physx=True, grey=0, switches=("-unattended",)):
        """One recording with a picture of 8 x 8, the left half in `grey`."""
        out = self.dir / name / "run.csv"
        out.parent.mkdir()
        started = time.time() - 5
        out.write_text("row")
        (out.parent / "run.census.tsv").write_text("T")
        pixels = b"".join(bytes([grey] * 12 + [0] * 12) for _ in range(8))
        (out.parent / "view.bmp").write_bytes(b"BM" + struct.pack("<IIIIiiHH", 0, 0, 54, 40, 8, 8, 1, 24) + bytes(24) + pixels)
        manifest.write(out, self.dir, "a" * 64, switches, self.dir / "t.tape", 30, physx, started, 0)
        return manifest.path_of(out)

    def test_recording_is_accepted_once_the_switch_is_proved(self):
        first = self.record("on")
        self.assertIn("view", scenes.refusal(first.parent / "run.csv"))
        manifest.prove_view(self.dir, first, self.record("again"), self.record("off", physx=False, grey=200))
        later = self.record("later").parent
        self.assertEqual((scenes.refusal(later / "run.csv"), scenes.refusal(later / "run.census.tsv")), ("", ""))
        self.assertIn("sound off", scenes.refusal(self.record("silent", switches=("-nosound",)).parent / "run.csv"))

    def test_switch_that_changes_nothing(self):
        with self.assertRaisesRegex(ValueError, "no shot changes"):
            manifest.prove_view(self.dir, self.record("on"), self.record("again"), self.record("off", physx=False))
        with self.assertRaisesRegex(ValueError, "no shot changes"):  # two runs differ as much with the switch on
            manifest.prove_view(self.dir, self.record("on2"), self.record("again2", grey=200), self.record("off2", physx=False, grey=200))

    def test_plan_of_the_needed_recordings(self):
        import record_needed
        game = json.loads((ROOT / "games/mirrors-edge.json").read_text(encoding="utf-8"))
        plan = record_needed.plan(game)
        self.assertEqual([i[4] for i in plan[:3]], ["on", "on", "off"])
        for scene in game["night"]["scenes"]:
            self.assertEqual([i[3] for i in plan if i[3].startswith(scene["pc"])], [scene["pc"], scene["pc"] + ".run2", scene["pc"] + ".run3"])

    def test_changed_film_changes_the_hash(self):
        cache = self.dir / "c.json"
        movies = self.dir / "game/TdGame/Movies"
        first = manifest.folder_digest(movies, cache)
        self.assertEqual(first, manifest.folder_digest(movies, cache))
        (movies / "a.bik").write_bytes(b"other film")
        self.assertNotEqual(first, manifest.folder_digest(movies, cache))


if __name__ == "__main__":
    unittest.main()
