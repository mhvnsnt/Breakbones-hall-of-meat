"""The replay of the kept samples notices a check that stopped working, and a commit that moves check and expectation together."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gates import proofs, rules  # noqa: E402

CHECK = """import sys
text = open(sys.argv[1]).read()
if "bad" in text: print("RED   {code} 1")
sys.exit({exit} if "bad" in text else 0)
"""


class Proofs(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        (self.dir / "one").mkdir()
        (self.dir / "one/sample.txt").write_text("good\n")
        self.checker()

    def checker(self, code="case-absent", exit=1):
        (self.dir / "one/check.py").write_text(CHECK.format(code=code, exit=exit))

    def prove(self, **changes):
        fixture = {"kind": "reader switch", "run": ["{python}", "{here}/check.py", "{here}/sample.txt"], "clean": True,
                   "switches": {"fault": {"replace": {"sample.txt": [["good", "bad"]]}, "red": ["case-absent"]}}}
        fixture.update(changes)
        (self.dir / "one/fixture.json").write_text(json.dumps(fixture))
        return proofs.check({}, [self.dir])

    def test_a_check_that_goes_red_on_its_fault_is_shown_and_the_sample_is_untouched(self):
        v = self.prove()
        self.assertEqual((v.reds, v.greens), ({}, {"clean-sample": 1, "reader-switch": 1}))
        self.assertIn("comparer only", v.greys["unproved"]["case-absent"])
        self.assertIn("no kept sample", v.greys["unproved"]["case-skip"])
        self.assertEqual((self.dir / "one/sample.txt").read_text(), "good\n")

    def test_a_check_that_no_longer_sees_its_fault_is_red(self):
        self.checker(exit=0)
        self.assertIn("not 1", self.prove().reds["proof-fails"]["one/fault"])

    def test_red_for_another_reason_is_not_a_proof(self):
        self.checker(code="case-skip")
        self.assertIn("red for case-skip, not for case-absent", self.prove().reds["proof-fails"]["one/fault"])

    def test_a_switch_that_changes_nothing_is_red(self):
        v = self.prove(switches={"fault": {"replace": {"sample.txt": [["absent", "x"]]}, "red": ["case-absent"]}})
        self.assertIn("changes nothing", v.reds["proof-fails"]["one/fault"])

    def test_a_red_clean_sample_and_an_empty_folder_are_red(self):
        (self.dir / "one/sample.txt").write_text("good bad\n")
        self.assertIn("one", self.prove().reds["proof-fails"])
        self.assertIn("no-fixtures", proofs.check({}, [self.dir / "one"]).reds)

    def test_only_a_saved_failure_or_a_cause_switch_lifts_unproved(self):
        for kind in ("saved failure", "cause switch"):
            v = self.prove(kind=kind)
            self.assertNotIn("case-absent", v.greys["unproved"])
            self.assertEqual(v.greens["proved-check"], 1)

    def test_a_program_without_codes_is_matched_by_its_words(self):
        fault = {"replace": {"sample.txt": [["good", "bad"]]}, "red": ["case-absent"]}
        self.assertEqual(self.prove(switches={"fault": dict(fault, says=["^RED"])}).reds, {})
        self.assertIn("never says", self.prove(switches={"fault": dict(fault, says=["slower"])}).reds["proof-fails"]["one/fault"])


class Rules(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.repo = Path(folder.name)
        self.git("init", "-q")
        self.commit("tools/cook_check/cook_check.py", "tools/cook_check/known.tsv", "other.txt")
        self.base = self.git("rev-parse", "HEAD")

    def git(self, *words):
        return subprocess.run(["git", "-C", str(self.repo), "-c", "user.name=t", "-c", "user.email=t@t", *words], check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, *names):
        for name in names:
            path = self.repo / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text((path.read_text() if path.is_file() else "") + "line\n")
        self.git("add", "-A")
        self.git("commit", "-qm", "x")

    def test_checker_and_expected_result_in_one_commit_are_red(self):
        self.commit("tools/cook_check/cook_check.py", "tools/cook_check/known.tsv")
        self.assertEqual(list(rules.check(self.repo, self.base).reds), ["checker-and-expected"])

    def test_an_accepted_commit_is_grey_and_the_next_one_red(self):
        self.commit("tools/cook_check/cook_check.py", "tools/cook_check/known.tsv")
        read = {self.git("rev-parse", "HEAD"): "read by a reviewer"}
        v = rules.check(self.repo, self.base, accepted=read)
        self.assertEqual((v.reds, list(v.greys), v.greens), ({}, ["accepted-commit"], {}))
        self.commit("tools/cook_check/cook_check.py", "tools/cook_check/known.tsv")
        self.assertEqual(list(rules.check(self.repo, self.base, accepted=read).reds), ["checker-and-expected"])
        bad = self.repo / "accepted.tsv"
        bad.write_text("1692aeba\tshort\n")
        with self.assertRaises(ValueError):
            rules.accepted_commits(bad)

    def test_two_commits_or_new_files_are_green(self):
        self.commit("tools/cook_check/cook_check.py", "other.txt")
        self.commit("tools/cook_check/known.tsv")
        self.commit("tools/gate.py", "tests/fixtures/a/fixture.json")
        self.commit("tools/gate.py", "tests/fixtures/a/fixture.json")  # neither exists at the parent
        v = rules.check(self.repo, self.base)
        self.assertEqual((v.reds, v.greens), ({}, {"commit": 4}))


if __name__ == "__main__":
    unittest.main()
