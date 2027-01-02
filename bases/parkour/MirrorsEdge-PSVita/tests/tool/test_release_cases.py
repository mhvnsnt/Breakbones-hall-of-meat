#!/usr/bin/env python3
"""The step that runs the cases: only the programs of this commit, and a first failure that a retry cannot hide."""
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gates import plan  # noqa: E402

CASES = ROOT / "tools/deploy/recipes/cases.py"
FAILS = "#!/bin/sh\necho \"    FAIL 1 == 2\"\necho \"FAIL $2\"\nexit 1\n"
PASSES = "#!/bin/sh\necho \"PASS $2\"\n"


@unittest.skipIf(os.name == "nt", "the test programs are shell scripts")
class ReleaseCases(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = Path(folder.name)
        (self.work / "lzo").mkdir()
        (self.work / "host").mkdir()

    def program(self, text, folder="lzo", name="tests"):
        path = self.work / folder / name
        path.write_text(text)
        path.chmod(0o755)
        return hashlib.sha256(path.read_bytes()).hexdigest()

    def run_cases(self, sha, programs, of=None):
        rows = [plan.row(f"case/{p}/{c}", "host", "case", trigger=p) for p, c in (("more", "second"), ("tests", "first"))]
        plan.write(self.work / "expected.tsv", rows, sha)
        (self.work / "tests.json").write_text(json.dumps(dict(commit=of or sha, programs=programs)))
        return subprocess.run([sys.executable, "-B", str(CASES), str(self.work / "expected.tsv"), str(self.work),
                               str(self.work / "lzo"), str(self.work / "host")], capture_output=True, text=True)

    def notes(self):
        return sorted(p.stem for p in (self.work / "first-failures").glob("*/*.txt"))

    def test_a_retry_of_the_same_program_keeps_the_first_failure(self):
        programs = dict(tests=self.program(FAILS), more=self.program(PASSES, "host", "more"))
        self.assertIn("FAIL 1 PASS 1", self.run_cases("a" * 40, programs).stdout)
        self.assertEqual(self.notes(), [])
        self.run_cases("a" * 40, programs)
        self.assertEqual(self.notes(), ["first"])
        self.run_cases("a" * 40, programs)
        self.assertEqual(self.notes(), ["first"])

    def test_another_program_or_commit_starts_with_no_note(self):
        more = self.program(PASSES, "host", "more")
        old = dict(tests=self.program(FAILS), more=more)
        self.run_cases("a" * 40, old)
        self.run_cases("a" * 40, old)
        new = dict(tests=self.program(PASSES), more=more)
        done = self.run_cases("a" * 40, new)
        self.assertIn("tests/first: the first failure was of another program", done.stdout)
        self.assertEqual(self.notes(), [])
        self.run_cases("a" * 40, dict(tests=self.program(FAILS), more=more))
        self.run_cases("b" * 40, dict(tests=self.program(FAILS), more=more))
        self.assertEqual(self.notes(), [])

    def test_a_program_of_another_commit_runs_nothing(self):
        programs = dict(tests=self.program(PASSES), more=self.program(PASSES, "host", "more"))
        done = self.run_cases("a" * 40, programs, of="b" * 40)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("are of bbbbbbbbbbbb", done.stderr)
        self.program(FAILS)  # the file of the last cook, not the one that was linked
        done = self.run_cases("a" * 40, programs)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("is not the program that was linked", done.stderr)
        self.assertFalse((self.work / "cases").exists())


if __name__ == "__main__":
    unittest.main()
