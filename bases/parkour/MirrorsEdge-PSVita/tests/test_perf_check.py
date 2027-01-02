import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import perf_check


def log(fps=29.5, p99=38.0, boot=60000, heap=1000, more=""):
    return (f"characters_ms=1.0 total_boot_ms={boot}\nmemory rc=0 heap_used={heap} heap_free=1\n"
            f"scene frames 480 in 16.19 s, frame ms min 19.76 median 33.36 p99 {p99} max 111.84, {fps} fps; pad errors 0\n{more}")


MINIMI = ("SP01 cast not drawn: WP_FNMinimi.SK_FNMinimi TdSharedContent.TdWeapon_Machinegun_FNMinimi: "
          "no cooked weapon")


def record(folder, places, result="pass", drop=0):
    """A run folder. places: (zone, checkpoint, frames, tick ms, interval ms, draws) in the order of the route."""
    folder.mkdir()
    rows, table, frame = [], ["frame\tzone\tcheckpoint\tresult"], 0
    for zone, checkpoint, count, tick, interval, draws in places:
        table.append(f"{frame}\t{zone}\t{checkpoint}\trunning")
        frame += count
        rows += [struct.pack("<Q16I3fI2HI", 0, int(interval * 1000), int(tick * 1000), *[0] * 14, 0, 0, 0, 0, draws, 0, 0)] * count
    table.append(f"{frame - 1}\t{places[-1][0]}\t{places[-1][1]}\t{result}")
    rows = rows[:len(rows) - drop]
    (folder / "frames.bin").write_bytes(struct.pack("<4sIIII64s44s", b"MEFP", 1, len(rows[0]), len(rows), 0, b"E", b"") + b"".join(rows))
    (folder / "flight.tsv").write_text("\n".join(table) + "\n")
    (folder / "boot.log").write_text(log())


ROUTE = [(0, "Start", 400, 9, 33.3, 500), (2, "Office", 400, 27, 33.3, 600), (3, "Fight", 400, 30, 40, 700)]


class PerfCheck(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.old, self.new = Path(self.dir.name, "old"), Path(self.dir.name, "new")
        self.old.mkdir()
        self.new.mkdir()
        (self.old / "roof.log").write_text(log())

    def run_check(self, text=None):
        if text is not None:
            (self.new / "roof.log").write_text(text)
        return perf_check.main([str(self.old), str(self.new)])

    def test_same_or_faster_is_green(self):
        self.assertEqual(self.run_check(log()), 0)
        self.assertEqual(self.run_check(log(fps=30, p99=30, boot=1000, heap=10)), 0)

    def test_each_measure_can_be_red(self):
        for change in ({"fps": 28.5}, {"p99": 43}, {"boot": 64000}, {"heap": 1100}):
            with self.subTest(change):
                self.assertEqual(self.run_check(log(**change)), 1)

    def test_skipped_actor_is_red(self):
        self.assertEqual(self.run_check(log(more="SP01 cast not drawn: Office #404 Paper\n")), 1)

    def test_script_error_is_red(self):
        self.assertEqual(self.run_check(log(more="script errors at the end: 0\n")), 0)
        self.assertEqual(self.run_check(log(more="script error: native not implemented: A.B.C\n")), 1)

    def test_known_gap_is_printed_and_is_not_red(self):
        out = io.StringIO()
        with mock.patch.dict(perf_check.KNOWN, {MINIMI: "its reason"}), contextlib.redirect_stdout(out):
            self.assertEqual(self.run_check(log(more=MINIMI + "\n")), 0)
        self.assertIn("KNOWN roof: " + MINIMI, out.getvalue())
        self.assertIn("its reason", out.getvalue())

    def test_a_weapon_that_is_not_drawn_is_red(self):
        self.assertEqual(self.run_check(log(more=MINIMI + "\n")), 1)

    def test_only_the_exact_known_line_is_accepted(self):
        for line in (MINIMI.replace("no cooked weapon", "another weapon skeleton"),
                     MINIMI.replace("FNMinimi", "FNSCARL"),
                     "SP01 cast not drawn: WP_Remington870.SK_Remington870 "
                     "TdSharedContent.TdWeapon_Shotgun_Remington870: no cooked weapon",
                     "SP01 cast not drawn: CH_TKY_Cop_Support.SK_TKY_Cop_Support_LowPoly "
                     "TdGame.TdBotPawn_Gunner: no cooked mesh",
                     MINIMI + " and more"):
            with self.subTest(line), mock.patch.dict(perf_check.KNOWN, {MINIMI: "its reason"}):
                self.assertEqual(self.run_check(log(more=line + "\n")), 1)
                self.assertEqual(self.run_check(log(more=MINIMI + "\n" + line + "\n")), 1)

    def test_missing_route_or_unfinished_log_is_red(self):
        self.assertEqual(self.run_check(), 1)
        self.assertEqual(self.run_check("SP01 live stick mode\n"), 1)

    def test_every_scene_of_a_log_is_judged(self):
        line = "scene frames 480 in 16.19 s, frame ms min 19.76 median 33.36 p99 38.0 max 111.84, 26.0 fps\n"
        (self.old / "roof.log").write_text(log(more=line))
        self.assertEqual(self.run_check(log(more=line)), 0)
        self.assertEqual(self.run_check(log(more=line.replace("26.0", "23.0"))), 1)
        self.assertEqual(self.run_check(log()), 1)  # a zone of the reference is missing

    def test_every_place_of_a_route_is_judged(self):
        (self.old / "roof.log").unlink()
        record(self.old / "flight", ROUTE)
        for name, change, code in (("same", {}, 0), ("noise", {3: 30.4}, 0), ("median", {3: 30.6}, 1), ("slow", {4: 55}, 1)):
            with self.subTest(name):
                last = list(ROUTE[2])
                for i, value in change.items():
                    last[i] = value
                self.new = Path(self.dir.name, name)
                self.new.mkdir()
                record(self.new / "flight", ROUTE[:2] + [tuple(last)])
                self.assertEqual(self.run_check(), code)

    def test_a_signature_accepts_one_window_and_the_pilot_has_a_limit(self):
        (self.old / "roof.log").unlink()
        record(self.old / "flight", ROUTE)
        record(self.new / "flight", ROUTE[:2] + [(3, "Fight", 400, 30.8, 40, 700)])
        signed = self.new / "signed.tsv"
        rows = [f"flight\tFight\t{m}\t{{}}\t{{}}\tthe turn of the policemen" for m in ("tick", "tick_p90")]
        for rise, who, code in ((.9, "pilot", 0), (.7, "pilot", 1), (2, "pilot", 2), (2, "owner", 0), (.9, "agent", 2)):
            with self.subTest((rise, who)):
                signed.write_text("\n".join(rows).format(rise, who, rise, who))
                self.assertEqual(self.run_check(), code)

    def test_a_run_without_an_end_a_place_or_a_picture_is_red(self):
        (self.old / "roof.log").unlink()
        record(self.old / "flight", ROUTE)
        for name, places, more in (("fail", ROUTE, dict(result="fail")), ("place", ROUTE[:2], {}), ("record", ROUTE, dict(drop=200)),
                                   ("draws", ROUTE[:2] + [(3, "Fight", 400, 30, 40, 0)], {})):
            with self.subTest(name):
                self.new = Path(self.dir.name, name)
                self.new.mkdir()
                record(self.new / "flight", places, **more)
                self.assertEqual(self.run_check(), 1)
        self.new = Path(self.dir.name, "alone")
        self.new.mkdir()
        (self.new / "flight.log").write_text(log())
        self.assertEqual(self.run_check(), 1)

    def test_a_short_window_is_grey(self):
        (self.old / "roof.log").unlink()
        record(self.old / "flight", ROUTE + [(4, "Lift", 50, 10, 33.3, 500)])
        record(self.new / "flight", ROUTE + [(4, "Lift", 50, 20, 33.3, 500)])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(self.run_check(), 0)
        self.assertIn("GREY flight: Lift", out.getvalue())

    def test_no_reference_is_an_error(self):
        (self.old / "roof.log").unlink()
        self.assertEqual(self.run_check(log()), 2)


if __name__ == "__main__":
    unittest.main()
