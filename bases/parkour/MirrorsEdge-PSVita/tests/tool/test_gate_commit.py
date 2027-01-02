#!/usr/bin/env python3
"""The gate of a built commit, on a small source tree and work folder. Every way to pass by not running is red."""
import datetime
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from gates import commit, plan  # noqa: E402
from gates.verdict import Verdict  # noqa: E402

GAME = {"programs": {"tests": ["ZLIB"], "more": []}, "not_built": {"without_zlib": "ZLIB"},
        "other_game_prefix": "OTHER_", "other_game": {"other": {"needs": "OTHER_DATA", "why": "its level is not here"}},
        "images": [{"name": "end", "chapter": "C1", "cameras": "end.tsv"}], "gates": ["units", "cases"]}
SUM = "{} cases, 0 failed, 0 checks failed, 0 passed, 0 partial, {} skipped\n"
TODAY = datetime.date(2026, 12, 23)


def passed(name):
    return f"PASS {name}\n" + SUM.format(1, 0)


def skipped(name, why="    SKIP: no data\n"):
    return f"{why}FAIL {name}\n1 cases, 1 failed, 0 checks failed, 0 passed, 0 partial, 0 skipped\n"


class CommitGate(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = Path(folder.name)
        self.src = self.work / "src"
        self.put("src/CMakeLists.txt", "add_executable(tests tests/unit/test_a.cpp)\n"
                 "target_sources(more PRIVATE\n  tests/unit/test_b.cpp)\n")
        self.put("src/tests/unit/test_a.cpp", "TEST(data) {\n}\nTEST(open_case) {\n}\n#ifdef ZLIB\nTEST(zlib) {\n}\n"
                 "#else\nTEST(without_zlib) {\n}\n#endif\nTEST(other) {\n    getenv(\"OTHER_DATA\");\n}\n")
        self.put("src/tests/unit/test_b.cpp", "TEST(second) {\n}\n")
        self.put("src/end.tsv", "# zone\tcamera\nE6\tdoor\t1\nE7\troof\t2\n")
        self.put("src/tools/deploy/recipes/units.sh", "cd $H\n./unit_tests --no-skip > $WORK/units.txt\n")
        self.put("src/tools/deploy/recipes/known-failures.tsv", "# comment\ncase\tsince\tuntil\treason\n")
        plan.write(self.work / "expected.tsv", plan.make(self.src, GAME), "abc")
        os.utime(self.work / "expected.tsv", (1, 1))
        for program, case in (("tests", "data"), ("tests", "open_case"), ("tests", "zlib"), ("more", "second")):
            self.case(program, case, passed(case))
        self.case("tests", "other", skipped("other"))
        self.put("units.txt", "PASS open_case\n    SKIP: no data\nFAIL data\nPASS zlib\nFAIL other\n" + SUM.format(4, 0))
        self.put("image-end.tsv", "camera\tmaterial\tstate\ndoor\tM1\tok\nroof\tM2\texception\n")
        self.config = {"build": [], "cook": {"run": "true"}, "pack": "true", "gates": []}

    def put(self, name, text):
        path = self.work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def case(self, program, case, text):
        self.put(f"cases/{program}/{case}.txt", text)

    def check(self, gates=("units", "cases")):
        return commit.check(GAME, self.work, self.src, self.config, TODAY, list(gates))

    def assertRed(self, code, item):
        verdict = self.check()
        self.assertEqual({c: list(i) for c, i in verdict.reds.items()}, {code: [item]})
        self.assertEqual(verdict.code, 1)

    def test_a_clean_build_is_green_and_the_other_game_stays_grey(self):
        verdict = self.check()
        self.assertEqual(verdict.reds, {})
        self.assertEqual(verdict.greys, {"does-not-apply": {"other": "its level is not here (OTHER_DATA)"}})

    def test_a_skip_is_red_with_or_without_its_reason(self):
        self.case("tests", "data", skipped("data"))
        self.assertRed("case-skip", "data")
        self.case("tests", "data", skipped("data", why=""))
        self.assertRed("case-skip", "data")

    def test_the_old_exit_code_of_a_skip_is_red_too(self):
        self.case("tests", "data", "    SKIP: no data\nSKIP data\n" + SUM.format(1, 1))
        self.assertRed("case-skip", "data")

    def test_a_longer_name_does_not_stand_for_the_case(self):
        self.case("tests", "data", "PASS data_two\n" + SUM.format(1, 0))
        self.assertEqual(list(self.check().reds["case-fails"]), ["data"])

    def test_a_case_that_did_not_run_is_red(self):
        (self.work / "cases/more/second.txt").unlink()
        self.assertRed("case-absent", "second")
        self.case("more", "second", SUM.format(0, 0))
        self.assertRed("case-absent", "second")

    def test_a_case_that_no_program_builds_is_red(self):
        self.put("src/tests/unit/test_c.cpp", "TEST(forgotten) {\n}\n")
        plan.write(self.work / "expected.tsv", plan.make(self.src, GAME), "abc")
        os.utime(self.work / "expected.tsv", (1, 1))
        self.assertRed("case-absent", "forgotten")

    def test_the_list_comes_first_and_is_the_one_of_the_sources(self):
        os.utime(self.work / "expected.tsv")
        for path in (self.work / "cases").glob("*/*.txt"):
            os.utime(path, (5, 5))
        self.assertRed("list-late", "expected.tsv")
        rows = plan.make(self.src, GAME)
        plan.write(self.work / "expected.tsv", rows[1:], "abc")
        os.utime(self.work / "expected.tsv", (1, 1))
        self.assertRed("list-changed", "expected.tsv")
        (self.work / "expected.tsv").unlink()
        self.assertRed("no-list", "expected.tsv")

    def test_known_failures_have_a_day_and_an_end(self):
        self.case("tests", "data", "    FAIL a.cpp:1: x\nFAIL data\n")
        self.assertRed("case-fails", "data")
        known = "src/tools/deploy/recipes/known-failures.tsv"
        self.put(known, "data\t2026-12-20\t\twhy\n")
        self.assertEqual(self.check().greys["known-failure"], {"data": "why (3 days)"})
        self.assertEqual(self.check().code, 0)
        for line, code in (("data\t2026-12-01\t\twhy\n", "known-expired"),
                           ("data\t2026-12-01\t2026-12-22\twhy\n", "known-expired"), ("data needs lzo\n", "known-undated")):
            self.put(known, line)
            self.assertEqual(list(self.check().reds[code]), ["data"])
        self.put(known, "data\t2026-12-01\t2026-12-24\twhy\n")
        self.assertEqual(self.check().code, 0)

    def test_a_known_failure_does_not_excuse_a_skip(self):
        self.put("src/tools/deploy/recipes/known-failures.tsv", "data\t2026-12-20\t\twhy\n")
        self.case("tests", "data", skipped("data"))
        self.assertRed("case-skip", "data")

    def test_a_retry_keeps_the_first_failure(self):
        self.put("first-failures/tests/data.txt", "    FAIL a.cpp:1: x\nFAIL data\n")
        self.assertRed("case-failed-before", "data")

    def test_a_second_run_alone_is_printed_and_stays_red(self):
        self.case("tests", "data", "    FAIL a.cpp:9: hash == 5 (4 vs 5)\nFAIL data\n")
        self.put("alone/tests/data.txt", "PASS data\n")
        self.assertEqual(self.check().reds["case-fails"]["data"], "FAIL a.cpp:9: hash == 5 (4 vs 5); alone again: PASS")

    def test_a_case_that_does_not_apply_needs_its_reason(self):
        game = dict(GAME, other_game={"other": {"needs": "OTHER_DATA", "why": ""}})
        verdict = Verdict()
        self.assertEqual(commit.out_of_scope(game, {("tests", "other"): 'getenv("OTHER_DATA")'}, verdict), {})
        self.assertEqual(list(verdict.reds["scope"]), ["other"])

    def test_the_scope_is_checked_against_the_case(self):
        self.put("src/tests/unit/test_a.cpp", plan.read(self.src / "tests/unit/test_a.cpp").replace("OTHER_DATA", "ME_DATA"))
        self.assertEqual(list(self.check().reds["scope"]), ["other"])
        self.assertEqual(list(self.check().reds["case-skip"]), ["other"])

    def test_the_public_run_names_its_skips(self):
        self.put("src/tools/deploy/recipes/units.sh", "./unit_tests | tail -1\n")
        self.assertRed("units-no-skip", "units.sh")

    def test_a_public_run_with_only_its_last_line_is_red(self):
        self.put("units.txt", SUM.format(4, 2))
        self.assertRed("units-unnamed", "units.sh")
        self.put("units.txt", "PASS open_case\n")
        self.assertRed("units-cut", "units.sh")

    def test_each_camera_of_each_list_is_compared(self):
        self.put("image-end.tsv", "camera\tmaterial\tstate\ndoor\tM1\tok\n")
        self.assertRed("image-absent", "image/end/roof")
        self.put("image-end.tsv", "camera\tmaterial\tstate\ndoor\tM1\tok\nroof\tM2\tRED\n")
        self.assertRed("image-red", "image/end/roof")

    def test_the_cast_is_the_one_of_this_cook(self):
        self.put("src/tools/deploy/recipes/presence.sh", "check --reports $OLD/F2\n")
        self.assertRed("cast-of-another-cook", "presence.sh")

    def test_paths_outside_the_work_folder_are_declared(self):
        self.put("src/tools/deploy/recipes/cook.sh", "# /home/me/note\ncp /home/me/old/a $OUT\n")
        self.assertRed("path-outside", "/home/me/old/a")
        self.config["external"] = [{"name": "OLD", "path": "/home/me/old"}]
        self.assertEqual(self.check().code, 0)
        self.config["env"] = {"RECIPE": "/home/me/kit"}
        self.assertIn("recipe-outside", self.check().reds)

    def test_a_planned_gate_that_did_not_run_is_red(self):
        self.assertEqual(self.check(["units"]).reds, {"gate-absent": {"cases": "planned, and it did not run"}})

    def test_the_game_files_of_the_repository_plan_their_own_sources(self):
        root = Path(__file__).resolve().parents[2]
        for path in (root / "games").glob("*.json"):
            game = json.loads(path.read_text(encoding="utf-8"))
            rows = plan.make(root, game)
            self.assertFalse([r["id"] for r in rows if r["id"].startswith("case/-/")])
            verdict = commit.Verdict()
            commit.out_of_scope(game, plan.planned_cases(root, game)[0], verdict)
            self.assertEqual(verdict.reds, {})


if __name__ == "__main__":
    unittest.main()
