import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "pc_oracle"))
import hit_share  # noqa: E402

HEAD = "tick,frame,loc_x,loc_y,loc_z,vel_x,vel_y\n"


def line(start, side=0.0):
    """She stands until `start`, then runs along x, `side` units beside the line."""
    return HEAD + "".join(f"{t},{t},{max(0, t - start) * 10},{side if t > start else 0},0,{300 if t >= start else 0},0\n" for t in range(700))


class HitShare(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.at = Path(self.folder.name)

    def pc(self, seed, hits):
        """A policeman fires every 10 ticks from tick 200. Each hit takes 14 points."""
        table = self.at / f"pc{seed}.csv"
        table.write_text(line(90), encoding="utf-8")
        out, health, ammo = [], 100, 60
        for t in range(700):
            health -= 14 * (t in hits)
            ammo -= t >= 200 and t % 10 == 0
            out.append("\t".join(["P", str(t), "0", "0", "0", str(health)]))
            man = ["B", str(t), "TdBotPawn_Assault_1"] + ["0"] * 25
            man[21] = str(ammo)
            out.append("\t".join(man))
        Path(str(table) + ".bots").write_text("\n".join(out), encoding="utf-8")
        return str(table)

    def ours(self, seed, hits, start=90, side=0.0):
        table = self.at / f"of{seed}.tsv"
        Path(str(table) + ".ticks.csv").write_text(line(start, side), encoding="utf-8")
        out, health = ["H\t0\t0\t100\t-\t-"], 100
        for t in range(700):
            if t in hits:
                health -= 14
                out.append(f"H\t{t}\t0\t{health}\tTdBotPawn_Assault\tTdBotPawn_Assault_1")
            if t >= 200 and t % 10 == 2:
                out.append(f"S\t{t}\tTdBotPawn_Assault\tTdBotPawn_Assault_1\t1")
        (self.at / f"of{seed}.census.tsv").write_text("\n".join(out), encoding="utf-8")
        return str(table)

    def run_it(self, ours):
        pc = [self.pc(s, range(400 + s, 480 + s, 10)) for s in range(6)]
        with contextlib.redirect_stdout(io.StringIO()) as said:
            return hit_share.main(["--pc", *pc, "--ours", *ours]), said.getvalue()

    def test_the_same_fight_is_inside(self):
        code, said = self.run_it([self.ours(s, range(401 + s, 481 + s, 10)) for s in range(6)])
        self.assertEqual(code, 0, said)
        self.assertIn("48 hits", said)
        self.assertEqual(said.count("points of a hit 14 (14-14), 112 a life"), 2, said)

    def test_a_run_without_a_round_is_refused(self):
        silent = self.ours(1, [])
        census = Path(silent.removesuffix(".tsv") + ".census.tsv")
        census.write_text("\n".join(row for row in census.read_text(encoding="utf-8").split("\n") if row[0] != "S"), encoding="utf-8")
        code, said = self.run_it([self.ours(0, [400]), silent])
        self.assertEqual(code, 2)
        self.assertIn("no round fired in " + silent, said)

    def test_a_fight_that_kills_sooner_is_outside(self):
        code, said = self.run_it([self.ours(s, range(300 + s, 340 + s, 5)) for s in range(6)])
        self.assertEqual(code, 1, said)
        self.assertIn("death: p 0.00", said)

    def test_another_line_is_not_compared(self):
        code, said = self.run_it([self.ours(s, range(400 + s, 480 + s, 10), side=150) for s in range(6)])
        self.assertEqual(code, 2)
        self.assertIn("150 units from the line", said)

    def test_another_start_is_not_compared(self):
        code, said = self.run_it([self.ours(s, range(400 + s, 480 + s, 10), start=61) for s in range(6)])
        self.assertEqual(code, 2)
        self.assertIn("tick 61, on the PC at 90", said)

    def test_a_blow_is_not_a_hit(self):
        self.assertEqual(hit_share.first_life([(10, 3)], [(9, 100), (20, 75), (30, 34), (40, 20)])[2], [(30, 16), (40, 14)])


if __name__ == "__main__":
    unittest.main()
