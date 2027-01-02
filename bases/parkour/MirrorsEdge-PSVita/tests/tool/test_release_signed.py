"""A body or a collision file of another program never goes into a package."""
import contextlib
import hashlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RECIPE = ROOT / "tools/deploy/recipes"
sys.path.insert(0, str(RECIPE))
import signed  # noqa: E402

NEW, OLD = "ab" * 32, "cd" * 32


def index(revision, head=True):
    row = "1" * 64 + "2" * 64
    sign = hashlib.sha256(("ME-ALC-SAMPLES-1:" + revision + row).encode()).hexdigest()
    return ("@" + revision + "\n" if head else "") + row + sign + "\n"


class Signed(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.host, self.stage = Path(folder.name) / "host", Path(folder.name) / "stage"
        self.out = self.stage / "out"
        self.put(self.host / "generated/collision_revision.h", f'#define AMR_COLLISION_REVISION "{NEW}"\n')
        self.since = self.put(self.stage / "relink.log", "")
        os.utime(self.since, (1000, 1000))
        self.put(self.out / "plain/Core.amb", "AMB1\2\0\0\0" + NEW + "0" * 64)
        self.put(self.out / "sp01b/E0/alc3.sources", index(NEW))
        self.put(self.out / "sp01b/E0/collision/A.alc", "a")
        self.put(self.out / "sp00/collision/alc3.sources", index(NEW, head=False))
        self.put(self.out / "sp00/collision/B.alc", "b")
        self.note()

    def put(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())
        return path

    def note(self):
        with contextlib.redirect_stdout(io.StringIO()):
            signed.note(self.host, self.stage, self.since)

    def red(self):
        return [line.replace("\\", "/") for line in signed.check(self.host, self.stage, self.out)]

    def test_what_this_cook_made_is_good(self):
        self.assertEqual(self.red(), [])
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(signed.main(["signed.py", "check", str(self.host), str(self.stage), str(self.out)]), 0)

    def test_a_body_or_an_index_of_another_program_is_red(self):
        self.put(self.out / "plain/Core.amb", "AMB1\2\0\0\0" + OLD + "0" * 64)
        self.put(self.out / "sp01b/E0/alc3.sources", index(OLD))
        self.put(self.out / "sp00/collision/alc3.sources", index(OLD, head=False))
        self.assertEqual(self.red(), ["plain/Core.amb: the bodies are of another program", "sp00/collision/alc3.sources: signed by another program",
                                      "sp01b/E0/alc3.sources: signed by another program"])
        self.put(self.out / "sp01b/E0/alc3.sources", "@" + NEW + "\n" + index(OLD, head=False))  # a new header over old rows
        self.assertIn("sp01b/E0/alc3.sources: signed by another program", self.red())

    def test_a_collision_file_of_an_older_cook_is_red(self):
        self.put(self.out / "sp01b/E0/collision/C.alc", "old")
        self.assertEqual(self.red(), ["sp01b/E0/collision/C.alc: not made by this cook"])
        os.utime(self.out / "sp01b/E0/collision/C.alc", (900, 900))  # it was there before the cook began
        self.note()
        self.assertEqual(self.red(), ["sp01b/E0/collision/C.alc: not made by this cook"])

    def test_the_note_of_another_program_is_red(self):
        self.put(self.host / "generated/collision_revision.h", f'#define AMR_COLLISION_REVISION "{OLD}"\n')
        self.assertIn("collision.made is not of this program: cook again", self.red())
        (self.stage / "collision.made").unlink()
        self.assertIn("collision.made is not of this program: cook again", self.red())

    def test_nothing_to_check_is_red(self):
        (self.out / "sp01b/E0/alc3.sources").unlink()
        self.assertEqual(self.red(), ["sp01b/E0/collision: no alc3.sources for its collision"])
        for name in ("plain/Core.amb", "sp01b/E0/collision/A.alc", "sp00/collision/alc3.sources", "sp00/collision/B.alc"):
            (self.out / name).unlink()
        self.assertEqual(self.red(), ["no bodies at all", "no indices at all", "no collision at all"])

    def test_the_recipe_notes_and_checks(self):
        self.assertTrue((RECIPE / "cook.sh").read_text(encoding="utf-8").rstrip().endswith('signed.py" note "$H" "$S" relink.log'))
        self.assertIn("signed.py check $H $S $O || rc=1", (RECIPE / "presence.sh").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
