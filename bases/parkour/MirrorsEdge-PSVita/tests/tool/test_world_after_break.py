"""tools/world_after_break.py: equal worlds pass; a moved wall, a missing level, a lift that never lets go and a missing picture do not."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[2] / "tools" / "world_after_break.py"
WALL = "actor Map.TheWorld.PersistentLevel.InterpActor_3 hidden=0 collide=1 block=1 at={x},0,0 turn=0,0,0"
MEN = "actor Map.TheWorld.PersistentLevel.TdBotPawn_Riot_{n} hidden=0 collide=1 block=1 at=5,5,5 turn=0,0,0"


def world(frame, moment, x=10, level="Lift_Spt", n=4, health=100):
    rows = [f"player checkpoint=Roof health={health} weapon=- move_change=0 restart_forbidden=1", f"level {level}", WALL.format(x=x), MEN.format(n=n)]
    return "".join(f"{frame} {moment} {row}\n" for row in rows)


class WorldAfterBreak(unittest.TestCase):
    def compare(self, run, reference=None):
        with tempfile.TemporaryDirectory() as folder:
            a, b = Path(folder) / "a.world", Path(folder) / "b.world"
            a.write_text(reference or world(5, "respawn") + world(90, "free", x=40))
            b.write_text(run)
            done = subprocess.run([sys.executable, TOOL, a, "--", b], capture_output=True, text=True)
            return done.returncode, done.stdout

    def test_same_world_at_other_ticks(self):
        code, said = self.compare(world(700, "respawn", n=9) + world(801, "free", x=40))
        self.assertEqual(code, 0, said)

    def test_a_wall_elsewhere(self):
        code, said = self.compare(world(700, "respawn", x=11) + world(801, "free", x=40))
        self.assertEqual(code, 1)
        self.assertIn("InterpActor_3", said)

    def test_another_level(self):
        self.assertEqual(self.compare(world(700, "respawn", level="Lift_Aud") + world(801, "free", x=40))[0], 1)

    def test_other_health(self):
        self.assertEqual(self.compare(world(700, "respawn", health=80) + world(801, "free", x=40))[0], 1)

    def test_never_let_go(self):
        code, said = self.compare(world(700, "respawn"))
        self.assertEqual(code, 1)
        self.assertIn("never lets her go", said)

    def test_no_picture(self):
        self.assertEqual(self.compare("")[0], 1)

    def test_only_the_last_new_start_counts(self):
        code, said = self.compare(world(300, "respawn", x=99) + world(700, "respawn") + world(801, "free", x=40))
        self.assertEqual(code, 0, said)


if __name__ == "__main__":
    unittest.main()
