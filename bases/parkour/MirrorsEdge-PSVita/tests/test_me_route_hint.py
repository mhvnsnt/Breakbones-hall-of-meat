"""A route of the automatic player with the real menus: the level opens its window by itself, the game stands still, the player
closes it and goes on. Needs the player's files: ME_ROUTE_PROGRAM (me_auto_player), ME_ROUTE_DATA, ME_ROUTE_STAGE
(the stage of the Edge) and ME_MENUS_PACKAGES."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

PROGRAM, DATA, STAGE, PACKAGES = (os.environ.get(n) for n in ("ME_ROUTE_PROGRAM", "ME_ROUTE_DATA", "ME_ROUTE_STAGE", "ME_MENUS_PACKAGES"))
ROUTE = Path(__file__).resolve().parents[1] / "tools/routes/edge.route"


@unittest.skipUnless(all((PROGRAM, DATA, STAGE, PACKAGES)), "the player's files are not given")
class Hint(unittest.TestCase):
    def test_the_route_closes_the_hint_at_news_chopper(self):
        with tempfile.TemporaryDirectory() as home:
            table = os.path.join(home, "route.tsv")
            env = {**os.environ, "ME_ROUTE_MENUS": PACKAGES, "ME_SP01_DATA": DATA}
            run = subprocess.run([PROGRAM, "--chapter", "SP01a", DATA, STAGE, str(ROUTE), table, "News_Chopper"], env=env, text=True,
                                 encoding="utf-8", errors="replace", capture_output=True, timeout=900)
            hints = [line.split("\t")[2] for line in run.stdout.splitlines() if line.startswith("hint\t")]
            self.assertEqual(hints, ["paused 1"] * 3, run.stderr[-1500:])  # the three of this chapter, each once
            last = Path(table).read_text(encoding="utf-8").splitlines()[-1].split("\t")
            self.assertEqual(last[3], "SWAT_Response2", last)  # how the route itself ends is not judged here


if __name__ == "__main__":
    unittest.main()
