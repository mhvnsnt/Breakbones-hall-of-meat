import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gate_work

COLUMNS = ["frame", "checkpoint", "fighters", "actors", *gate_work.COUNTERS]


class GateWork(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.src, self.store = self.root / "src", self.root / "store"
        (self.src / "docs/engine").mkdir(parents=True)
        (self.src / "way.route").write_text("check A 5\n")
        self.game = self.src / "game.json"
        self.game.write_text("{}")
        (self.src / "game.work.tsv").write_text("# why\nwindow\tchapter\troute\tfrom\tseconds\n"
                                                "one\tC1\tway.route\tA\t20\ntwo\tC1\tway.route\tB\t20\n")
        self.git("init", "-q")
        self.old = self.commit("first")

    def git(self, *words):
        return subprocess.run(["git", "-C", str(self.src), "-c", "user.name=t", "-c", "user.email=t@t", *words],
                              check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, text):
        (self.src / "state").write_text(text)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", text)
        return self.git("rev-parse", "HEAD")

    def play(self, commit, window="one", run=None, ticks=320, peace=20, columns=COLUMNS, pack="p1", **counts):
        """The tables of one window: `peace` ticks without a fight, then the fight."""
        out = self.store / commit
        out.mkdir(parents=True, exist_ok=True)
        for n in [run] if run else (1, 2):
            rows = ["\t".join(columns)]
            for f in range(peace + ticks):
                row = dict.fromkeys(columns, 5) | counts | dict(frame=f, checkpoint="A", fighters=int(f >= peace))
                if f < peace:
                    row["bones"] = 9000  # work without a fight does not count
                rows.append("\t".join(str(row[c]) for c in columns))
            (out / f"{window}.{n}.work.tsv").write_text("\n".join(rows) + "\n")
        routes = {w["window"]: gate_work.text_hash(gate_work.route_of(w, self.src)) for w in gate_work.windows(self.game)}
        (out / "stamp.json").write_text(json.dumps(dict(commit=commit, pack=pack, routes=routes)))

    def both(self, commit, **counts):
        self.play(commit, "one", **counts)
        self.play(commit, "two")

    def pair(self, new, slower=0., window="one", runs=2, frames=300, **change):
        ms = lambda more: [[20. + (i % 10) / 10 + more + r * .3 for i in range(frames)] for r in range(runs)]
        data = dict(window=window, parent=self.old, commit=new, pack="p1", flags=dict(parent="", commit=""),
                    route=gate_work.text_hash(gate_work.route_of(gate_work.windows(self.game)[0], self.src)),
                    runs=dict(parent=ms(0), commit=ms(slower))) | change
        (self.store / "pairs").mkdir(exist_ok=True)
        (self.store / f"pairs/{window}-{self.old[:12]}-{new[:12]}.json").write_text(json.dumps(data))

    def check(self, *more):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = gate_work.main(["compare", "--game", str(self.game), "--src", str(self.src), "--store", str(self.store), *more])
        return code, out.getvalue()

    def assertRed(self, *reasons):
        code, text = self.check()
        self.assertEqual(code, 1, text)
        self.assertEqual([line.split()[1] + " " + line.split()[2].rstrip(":") for line in text.splitlines() if line.startswith("RED")],
                         list(reasons), text)
        return text

    def test_the_same_work_is_green_and_less_work_too(self):
        self.both(self.old)
        new = self.commit("same")
        self.both(new, bones=4)
        code, text = self.check()
        self.assertEqual(code, 0, text)
        self.assertIn("ok one: no counter rises", text)
        self.assertIn("ok two: no counter rises", text)

    def test_one_pose_more_per_tick_is_red_in_its_window_alone(self):
        self.both(self.old)
        self.both(self.commit("aim"), poses_aim=6)
        text = self.assertRed("rise-undeclared one", "pair-missing one")
        self.assertIn("per tick poses_aim 5.00 -> 6.00", text)

    def test_a_declared_rise_still_needs_the_pair_of_its_window(self):
        self.both(self.old)
        new = self.commit("aim\n\nSpeed: each policeman asks for his hand")
        self.both(new, poses_aim=6)
        self.assertRed("pair-missing one")
        self.pair(new, slower=.4)
        code, text = self.check()
        self.assertEqual(code, 0, text)
        self.assertIn("tick median +0.40 ms, p90 +0.40 ms on the console", text)

    def test_a_pair_of_something_else_is_refused(self):
        self.both(self.old)
        new = self.commit("aim\n\nSpeed: yes")
        self.both(new, poses_aim=6)
        for change in (dict(window="two"), dict(parent="0" * 40), dict(commit="0" * 40), dict(pack="p2"), dict(route="0"),
                       dict(flags=dict(parent="", commit="x"))):
            with self.subTest(change):
                self.pair(new)
                path = self.store / f"pairs/one-{self.old[:12]}-{new[:12]}.json"
                path.write_text(json.dumps(json.loads(path.read_text()) | change))
                self.assertRed("pair-of-another one")
        for change in (dict(runs=1), dict(frames=299)):
            with self.subTest(change):
                self.pair(new, **change)
                self.assertRed("pair-short one")

    def test_a_slow_pair_needs_the_right_signature(self):
        self.both(self.old)
        new = self.commit("aim\n\nSpeed: yes")
        self.both(new, poses_aim=6)
        for slower, by, green in ((.6, "", False), (.6, "pilot", True), (1.2, "pilot", False), (1.2, "owner", True)):
            with self.subTest((slower, by)):
                self.pair(new, slower=slower, signature=dict(by=by, why="the PC does it") if by else None)
                if green:
                    self.assertEqual(self.check()[0], 0)
                else:
                    self.assertRed("pair-slow one")

    def test_allocations_may_move_by_one_percent_between_two_runs(self):
        self.both(self.old, allocations=1000)
        new = self.commit("same")
        self.play(new, "two")
        self.play(new, "one", run=1, allocations=1005)
        self.play(new, "one", run=2, allocations=1000)
        self.assertEqual(self.check()[0], 0)
        self.play(new, "one", run=2, allocations=1020)
        self.assertRed("not-repeatable one")
        self.play(new, "one", allocations=1020)
        self.assertIn("allocations 1000.00 -> 1020.00", self.assertRed("rise-undeclared one", "pair-missing one"))

    def test_what_was_not_played_is_red(self):
        self.both(self.old)
        new = self.commit("next")
        self.assertRed("not-measured " + new[:12])
        self.play(new, "one")
        self.assertRed("window-missing two")
        self.play(new, "two", ticks=299)
        self.assertRed("fight-missing two")
        self.play(new, "two", columns=[c for c in COLUMNS if c != "allocations"])
        self.assertIn("has no allocations", self.assertRed("counter-missing two"))
        self.play(new, "two", draws=-1)
        self.assertRed("counter-missing two")
        self.play(new, "two")
        self.play(new, "two", run=2, bones=6)
        self.assertRed("not-repeatable two")
        self.play(new, "two")
        self.assertEqual(self.check()[0], 0)

    def test_a_counter_of_the_parent_cannot_disappear(self):
        self.play(self.old, "one", columns=COLUMNS + ["poses_sight"])
        self.play(self.old, "two")
        self.both(self.commit("next"))
        self.assertRed("counter-missing one")

    def test_another_route_or_pack_is_no_comparison(self):
        self.both(self.old)
        (self.src / "way.route").write_text("check A 9\n")
        new = self.commit("route")
        self.both(new)
        self.assertRed("route-differs one", "route-differs two")
        self.play(new, pack="p2")
        self.assertEqual(self.check()[0], 1)

    def test_a_gain_in_the_register_needs_its_pair(self):
        entry = self.src / "docs/engine/perf-poses.md"
        entry.write_text("---\nstatus: host-proven\n---\n")
        self.old = self.commit("entry")
        self.both(self.old)
        entry.write_text("---\nstatus: vita-measured\n---\n3 ms less\n")
        self.both(self.commit("gain"))
        self.assertRed("gain-without-pair perf-poses:".rstrip(":"))
        entry.write_text("---\nstatus: vita-measured\n---\n3 ms less, pair: one-1-2.json\n")
        self.both(self.commit("gain with pair"))
        self.assertEqual(self.check("--parent", self.old)[0], 0)

    def test_instructions_only_raise_an_alarm(self):
        self.both(self.old)
        new = self.commit("next")
        self.both(new)
        for commit, cost in ((self.old, 100), (new, 110)):
            for window in ("one", "two"):
                (self.store / commit / f"{window}.1.cost.tsv").write_text(
                    "\t".join(("frame",) + gate_work.PHASES) + "\n" +
                    "".join("\t".join(map(str, (f,) + (cost,) * 6)) + "\n" for f in range(340)))
        code, text = self.check()
        self.assertEqual(code, 0, text)
        self.assertIn("ALARM one: instructions of tick x1.100", text)

    def test_the_gate_says_grey_when_nothing_was_measured(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(gate_work.main(["commit", "--game", str(self.game), "--work", str(self.root)]), 0)
        self.assertIn("GREY work counts", out.getvalue())
        (self.root / "work-counts.json").write_text(json.dumps(dict(store=str(self.store), parent=self.old)))
        with contextlib.redirect_stdout(out):
            self.assertEqual(gate_work.main(["commit", "--game", str(self.game), "--work", str(self.root)]), 1)

    def test_the_windows_of_the_game_can_be_read(self):
        root = Path(__file__).resolve().parents[1]
        for w in gate_work.windows(root / "games/mirrors-edge.json"):
            self.assertIn(f"check {w['from']} ".encode(), gate_work.route_of(w, root))


if __name__ == "__main__":
    unittest.main()
