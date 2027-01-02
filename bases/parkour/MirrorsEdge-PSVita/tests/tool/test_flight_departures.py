"""Compare the two collectors through the first batch of sliced departures."""
import csv
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


@unittest.skipUnless(all(os.getenv(k) for k in ("ME_PLAYER_EXE", "ME_SP01_DATA", "ME_FLIGHT_STAGE")),
                     "requires the host runner, retail data and cooked stage")
class FlightDepartures(unittest.TestCase):
    def test_first_lift(self):
        with tempfile.TemporaryDirectory() as root:
            route = Path(root) / "lift.route"
            source = Path(__file__).resolve().parents[2] / "tools/routes/flight.route"
            sys.path.insert(0, str(source.parents[1]))
            from flight_stream_route import trial
            prefix, marker, _ = trial(source.read_text(encoding="utf-8")).partition("check Office_AfterCS 150\n")
            self.assertTrue(marker)
            route.write_text(prefix + marker, encoding="utf-8")

            def run(mode):
                output = Path(root) / (mode + ".tsv")
                env = dict(os.environ, ME_GC=mode, AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1")
                env["ME_STREAM_WATCH"] = str(source.with_suffix(".watch"))
                result = subprocess.run([env["ME_PLAYER_EXE"], env["ME_SP01_DATA"],
                                         env["ME_FLIGHT_STAGE"], route, output],
                                        env=env, capture_output=True, text=True, timeout=180)
                self.assertEqual(result.returncode, 0, result.stderr[-500:])
                with output.open(encoding="utf-8") as file:
                    rows = list(csv.DictReader(file, delimiter="\t"))
                for row in rows:
                    del row["memory_bytes"]
                self.assertEqual(rows[-1]["checkpoint"], "Office_AfterCS")
                clear = re.findall(r"^stream slice f(\d+) (\S+) clear ", result.stderr, re.M)
                gc = re.findall(r"^unload GC f(\d+) packages=1 removed=(\d+) ", result.stderr, re.M)
                owners = re.findall(r"^stream owner f(\d+) (\S+) departure .*longest=\S+ longest_us=\d+ read_us=\d+ ", result.stderr, re.M)
                self.assertEqual(owners, clear)
                arrivals = re.findall(r"^stream owner f(\d+) (\S+) arrival ", result.stderr, re.M)
                self.assertEqual(arrivals, re.findall(r"^stream slice f(\d+) (\S+) publication ", result.stderr, re.M))
                self.assertTrue(arrivals)
                reads = re.findall(r"^stream owner f\d+ (\S+) arrival reads=(\d+) bytes=(\d+) ", result.stderr, re.M)
                self.assertEqual(reads, [(name, "0", "0") for _, name in arrivals])
                bound = re.findall(r"^stream collision (\S+) bound$", result.stderr, re.M)
                self.assertEqual(bound, [name for _, name in arrivals])
                self.assertEqual(len(clear), 7)
                self.assertEqual([frame for frame, _ in clear], [frame for frame, _ in gc])
                return rows, clear, gc

            self.assertEqual(run("full"), run("indexed"))

    def test_prepared_level_survives_eight_clears(self):
        with tempfile.TemporaryDirectory() as root:
            stage = Path(root) / "sp01b"
            original = Path(os.environ["ME_FLIGHT_STAGE"]).resolve()
            (stage / "E0").mkdir(parents=True)
            for path in original.iterdir():
                if path.name != "E0":
                    (stage / path.name).symlink_to(path, target_is_directory=path.is_dir())
            for path in (original / "E0").iterdir():
                if path.name != "stream-ahead.txt":
                    (stage / "E0" / path.name).symlink_to(path, target_is_directory=path.is_dir())
            source = Path(__file__).resolve().parents[2] / "tools/routes/flight.route"
            hints = source.with_suffix(".stream-ahead.txt").read_text(encoding="utf-8")
            sys.path.insert(0, str(source.parents[1]))
            from flight_stream_route import trial
            prefix, marker, _ = trial(source.read_text(encoding="utf-8")).partition("check Plaza 12\n")
            self.assertTrue(marker)
            route = Path(root) / "office.route"
            route.write_text(prefix + marker, encoding="utf-8")
            env = dict(os.environ, ME_GC="indexed", AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1",
                       ME_STREAM_WATCH=str(source.with_suffix(".watch")))

            def run(plan):
                (stage / "E0/stream-ahead.txt").write_text(plan, encoding="utf-8")
                output = Path(root) / "flight.tsv"
                result = subprocess.run([env["ME_PLAYER_EXE"], env["ME_SP01_DATA"], stage, route,
                                         output], env=env, capture_output=True, text=True, timeout=180)
                self.assertEqual(result.returncode, 0, result.stderr[-500:])
                with output.open(encoding="utf-8") as file:
                    rows = list(csv.DictReader(file, delimiter="\t"))
                for row in rows:
                    del row["memory_bytes"]
                self.assertEqual(rows[-1]["checkpoint"], "Plaza")
                return rows, result.stderr

            # Without Escape_R1 ready the story waits for it, so the shortest list still names it.
            lines = hints.splitlines()
            first = lines.index("Escape_Off-R1_Slc_Lgts Escape_R1")
            baseline, _ = run("\n".join(lines[:first + 1]) + "\n")
            rows, log = run(hints)
            self.assertEqual(rows, baseline)
            milestones = re.findall(r"^stream ahead f(\d+) Escape_R1 (\S+)", log, re.M)
            self.assertEqual([x[1] for x in milestones], ["begin", "ready", "admitted"])
            start, ready, demand = [int(x[0]) for x in milestones]
            drops = [(int(f), name) for f, name in re.findall(r"^stream slice f(\d+) (\S+) clear ", log, re.M)
                     if ready < int(f) < demand]
            self.assertGreaterEqual(len(drops), 8)
            self.assertIn("Escape_Off_Spt", [name for _, name in drops])
            self.assertIn("stream collision Escape_R1 bound", log)
            transfer = re.findall(r"^stream slice f(\d+) Escape_R1 transfer ", log, re.M)
            self.assertEqual(len(transfer), 1)
            self.assertLess(start, ready)
            self.assertLessEqual(demand, int(transfer[0]))

            # The next package contains script. Its slots are chosen again at demand.
            chase = re.findall(r"^stream ahead f(\d+) Escape_R1-R2_Slc (\S+)", log, re.M)
            self.assertEqual([x[1] for x in chase], ["begin", "ready", "admitted"])
            self.assertEqual(len(re.findall(r"^stream worker f\d+ Escape_R1-R2_Slc ", log, re.M)), 1)
            self.assertIn("Escape_R1-R2_Slc publication", log)
            self.assertLess(int(chase[1][0]), int(chase[2][0]))

            plaza = re.findall(r"^stream ahead f(\d+) Escape_Plaza (\S+)", log, re.M)
            self.assertEqual([x[1] for x in plaza], ["begin", "ready", "admitted"])
            self.assertLess(int(plaza[1][0]), int(plaza[2][0]))
            self.assertIn("Escape_Plaza publication", log)
            owners = re.findall(r"^stream owner f\d+ (\S+) (?:arrival|departure) reads=(\d+) bytes=(\d+) ",
                                log, re.M)
            self.assertIn("Escape_Plaza_Spt", [name for name, _, _ in owners])
            self.assertEqual([(n, r, b) for n, r, b in owners if r != "0" or b != "0"], [])

    def test_console_delays_hold_no_level(self):
        """The levels arrive before the story waits for them at the console's speed, and 30 % below it.
        A player who skips the film of the Office gives them less time."""
        source = Path(__file__).resolve().parents[2] / "tools/routes/flight.route"
        sys.path.insert(0, str(source.parents[1]))
        from flight_stream_route import patient, skipping, trial
        figures = source.with_suffix(".console-stream.txt").read_text(encoding="utf-8")

        def slower(line):
            kind, name, *values = line.split()
            scale = {"record": lambda x: str(float(x) * 1.3), "reader": lambda x: str(round(int(x) * 1.3))}.get(kind)
            return " ".join([kind, name, *map(scale, values)]) if scale else line

        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            made = trial(source.read_text(encoding="utf-8"))
            (root / "watch.route").write_text(patient(made), encoding="utf-8")
            (root / "skip.route").write_text(patient(skipping(made)), encoding="utf-8")
            (root / "console.txt").write_text(figures, encoding="utf-8")
            (root / "slower.txt").write_text("\n".join(map(slower, figures.splitlines())), encoding="utf-8")
            runs = {}
            for name in ("watch-console", "watch-slower", "skip-console", "skip-slower"):
                route, speed = name.split("-")
                env = dict(os.environ, AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1",
                           ME_STREAM_CONSOLE=str(root / (speed + ".txt")), ME_STREAM_WATCH=str(source.with_suffix(".watch")))
                with (root / (name + ".log")).open("w", encoding="utf-8") as log:
                    runs[name] = subprocess.Popen([env["ME_PLAYER_EXE"], env["ME_SP01_DATA"], env["ME_FLIGHT_STAGE"],
                                                   root / (route + ".route"), root / (name + ".tsv")],
                                                  env=env, stdout=log, stderr=log)
            for name, run in runs.items():
                run.wait(timeout=300)
                log = (root / (name + ".log")).read_text(encoding="utf-8", errors="replace")
                with self.subTest(name):
                    # The guards at the last lift can shoot a player who waits there: exit 1.
                    self.assertIn(run.returncode, (0, 1), log[-500:])
                    with (root / (name + ".tsv")).open(encoding="utf-8") as file:
                        rows = list(csv.DictReader(file, delimiter="\t"))
                    self.assertEqual(rows[-1]["checkpoint"], "Plaza")
                    # The policemen come with this level. The PC shows it 0.4 s after the film. The
                    # white of the script starts 33 ticks after it, and the player moves after 49.
                    film = next(int(row["frame"]) for row in rows if row["checkpoint"] == "Office_AfterCS")
                    arrival = int(re.search(r"^stream owner f(\d+) Escape_Off-R1_Spt arrival", log, re.M)[1])
                    self.assertLess(arrival - film, 33)
                    # The larger share of a tick ends with the lock, and the film before it does not pay.
                    held = [int(f) for f in re.findall(r"^stream held f(\d+) ", log, re.M)]
                    self.assertTrue(all(film <= f < film + 49 for f in held), held)
                    self.assertEqual(re.findall(r"level wait begins .* frame=(\d+) missing=(.*)", log), [])
                    self.assertEqual(re.findall(r"^stream ahead f(\d+) (\S+) discard=(.*)", log, re.M), [])


if __name__ == "__main__":
    unittest.main()
