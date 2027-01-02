"""The whole training with the real menus: a person reads the same lessons in the same order as with our own HUD, the page of
objectives opens and closes, and the question comes at the end. Needs the player's files: ME_ROUTE_PROGRAM (me_auto_player),
ME_TRAINING_DATA, ME_TRAINING_STAGE, ME_CHARACTER_DIR and ME_MENUS_PACKAGES."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

NAMES = ("ME_ROUTE_PROGRAM", "ME_TRAINING_DATA", "ME_TRAINING_STAGE", "ME_CHARACTER_DIR", "ME_MENUS_PACKAGES")
PROGRAM, DATA, STAGE, _, PACKAGES = FILES = [os.environ.get(n) for n in NAMES]
ROUTE = Path(__file__).resolve().parents[1] / "tools/routes/tutorial.route"


def play(home, menus):
    """The rows of ME_ROUTE_TEXTS: tick, lesson, open or close, scene, text."""
    texts = Path(home, "texts%d.tsv" % menus)
    env = {**os.environ, "ME_ROUTE_TEXTS": str(texts)}
    env.pop("ME_ROUTE_MENUS", None)
    if menus:
        env["ME_ROUTE_MENUS"] = PACKAGES
    run = subprocess.run([PROGRAM, DATA, STAGE, str(ROUTE), os.path.join(home, "route.tsv")], env=env, text=True,
                         encoding="utf-8", errors="replace", capture_output=True, timeout=900)
    return run, [line.split("\t") for line in texts.read_text(encoding="utf-8").splitlines()]


def lessons(rows):
    """The texts that stay longer than one tick: our HUD shows one that the level takes back at once."""
    shown, out = {}, []
    for tick, _, what, scene, text in rows:
        if scene != "TutorialMessage":
            continue
        if what == "open":
            shown[text] = int(tick)
        elif int(tick) - shown.pop(text) > 1:
            out.append(text)
    return out


@unittest.skipUnless(all(FILES), "the player's files are not given")
class Training(unittest.TestCase):
    def test_every_lesson_shows_with_the_real_menus(self):
        with tempfile.TemporaryDirectory() as home:
            own, ours = play(home, False)
            pc, theirs = play(home, True)
        self.assertEqual((own.returncode, pc.returncode), (0, 0), pc.stderr[-1500:])
        self.assertEqual(len(lessons(ours)), 37)
        self.assertEqual(lessons(theirs), lessons(ours))
        self.assertEqual([r[2] for r in theirs if r[3] == "TdChallengeObjectives"], ["open", "close"])
        self.assertEqual(theirs[-1][2:4], ["open", "TdMessageBox"])
        self.assertNotIn("our menu", [r[3] for r in theirs])


if __name__ == "__main__":
    unittest.main()
