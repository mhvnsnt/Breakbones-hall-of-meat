"""The title above the pause is the name of the chapter in the save, in the language of the game.

It needs the player's files, so it is skipped without them:
  ME_UI_PROGRAM   the built amr_me_ui
  ME_UI_PACKAGES  a folder with the expanded packages, `maps` (Edge_p, Escape_p, Stormdrain_p) and `game`
"""
import os
import subprocess
import tempfile
import unittest

PROGRAM = os.environ.get("ME_UI_PROGRAM")
PACKAGES = os.environ.get("ME_UI_PACKAGES")


@unittest.skipUnless(PROGRAM and PACKAGES, "the player's files are not given")
class ChapterTitle(unittest.TestCase):
    def test_the_title_is_the_chapter_of_the_save(self):
        for chapter in ("SP01a", "SP01b", "SP02"):
            for language in ("INT", "FRA"):
                with self.subTest(chapter=chapter, language=language), tempfile.TemporaryDirectory() as folder:
                    # The program ends with 1 when the title differs from the localisation, and says both.
                    run = subprocess.run([PROGRAM, PACKAGES, "chapter", chapter, os.path.join(folder, "save")], text=True,
                                         encoding="utf-8", capture_output=True, env={**os.environ, "ME_LANGUAGE": language})
                    self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                    self.assertIn("same\t" + chapter, run.stdout)


if __name__ == "__main__":
    unittest.main()
