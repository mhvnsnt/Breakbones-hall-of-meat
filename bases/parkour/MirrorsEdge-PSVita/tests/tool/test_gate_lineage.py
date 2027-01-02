#!/usr/bin/env python3
"""The two gates of a package against the card, on a small repository."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from gates import lineage  # noqa: E402

MAIN = '''// "/old.flag" was taken out
const bool a = there(ROOT "/fast.flag");  /* there(ROOT "/gone.flag") */
print("put ux0:/data/said.flag there");
const std::string name = "pmu" + std::to_string(set);
there((ROOT "/" + name + ".flag").c_str());
there(root + "/" + folder + "/live.flag");
'''


class Lineage(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.repo = self.root / "repo"
        (self.repo / "src").mkdir(parents=True)
        self.git("init", "-q", "-b", "main")
        self.base = self.commit("base", "src/main.cpp", MAIN)
        self.git("checkout", "-q", "-b", "card")
        self.first = self.commit("speed one", "one.txt", "1")
        self.second = self.commit("speed two", "two.txt", "2")
        self.git("checkout", "-q", "-b", "new", self.base)
        self.commit("other work", "three.txt", "3")
        self.config = {"card": str(self.root / "card.json"), "pack": "true"}
        self.card(self.second)

    def git(self, *args):
        return subprocess.run(["git", "-C", str(self.repo), "-c", "user.name=t", "-c", "user.email=t@t",
                               "-c", "core.autocrlf=false", *args], check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, subject, name, text):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        self.git("add", "-A")
        self.git("commit", "-qm", subject)
        return self.git("rev-parse", "HEAD")

    def card(self, commit):
        Path(self.config["card"]).write_text(json.dumps({"commit": commit}), encoding="utf-8")

    def check(self, files=(), game=None):
        return lineage.check(self.config, game or {}, self.repo, self.git("rev-parse", "HEAD"), self.repo, files)

    def reds(self, **kw):
        return {code: sorted(items) for code, items in self.check(**kw).reds.items()}

    def test_a_commit_of_the_card_that_is_not_here_is_red(self):
        self.assertEqual(self.reds(), {"lineage": sorted([self.first[:12], self.second[:12]])})

    def test_an_equal_patch_and_a_merge_both_count_as_here(self):
        self.git("cherry-pick", self.first)
        self.assertEqual(self.reds(), {"lineage": [self.second[:12]]})
        self.git("merge", "-q", "--no-edit", "card")
        self.assertEqual(self.reds(), {})

    def test_an_accepted_commit_needs_its_reason(self):
        self.git("cherry-pick", self.first)
        self.commit("list", lineage.ACCEPTED, f"# commit\treason\n{self.second}\t\n")
        self.assertEqual(self.reds(), {"lineage": [self.second[:12]]})
        self.commit("reason", lineage.ACCEPTED, f"{self.second}\treplaced by the work of three\n")
        verdict = self.check()
        self.assertEqual(verdict.reds, {})
        self.assertEqual(verdict.greys["left-behind"], {self.second[:12]: "replaced by the work of three"})

    def test_an_unknown_card_is_red(self):
        for text in ("", "{}", '{"commit": ""}', '{"commit": "' + "0" * 40 + '"}', "[]"):
            Path(self.config["card"]).write_text(text, encoding="utf-8")
            self.assertEqual(self.reds(), {"card-unknown": ["card.json"]}, text)
        Path(self.config["card"]).unlink()
        self.assertEqual(self.reds(), {"card-unknown": ["card.json"]})
        del self.config["card"]
        self.assertEqual(self.reds(), {})
        self.assertEqual(self.reds(game={"card": True}), {"card-unknown": ["config"]})

    def test_a_merge_that_wrote_lines_itself_is_named(self):
        self.git("checkout", "-q", "-b", "side", self.base)
        self.commit("side", "one.txt", "other")
        self.git("checkout", "-q", "card")
        with self.assertRaises(subprocess.CalledProcessError):  # both sides wrote this file
            self.git("merge", "-q", "side")
        merge = self.commit("both", "one.txt", "neither")
        self.card(merge)
        self.git("checkout", "-q", "new")
        self.assertEqual(list(self.check().greys["merge-with-own-lines"]), [merge[:12]])

    def test_a_switch_that_no_source_reads_is_red(self):
        self.card(self.base)
        self.config["switches"] = {"fast.flag": "", "pmu3.flag": "", "sp00/live.flag": ""}
        self.config["pack"] = 'touch "$OUT/fast.flag"'
        self.assertEqual(self.reds(files=["fast.flag", "a.bin"]), {})
        self.config["switches"] = dict.fromkeys(["old.flag", "gone.flag", "said.flag", "pmu.flag", "fast2.flag"], "")
        self.config["pack"] = 'touch "$OUT/packed.flag"'
        self.assertEqual(self.reds(files=["cooked.flag"]), {"switch-unknown": sorted(
            [*self.config["switches"], "packed.flag", "cooked.flag"])})

    def test_a_switch_with_an_unreadable_name_is_said(self):
        self.commit("list", "src/main.cpp", 'there(ROOT "/" + word + ".flag");')
        self.assertEqual(list(self.check().greys["switch-unclear"]), ['main.cpp: word + ".flag"'])


if __name__ == "__main__":
    unittest.main()
