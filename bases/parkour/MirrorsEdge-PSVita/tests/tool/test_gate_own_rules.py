"""The gate of our own rules on made-up sources: a program of two PC functions stands in for the executable."""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gates import own_rules  # noqa: E402
from gates.verdict import Verdict  # noqa: E402

FILE = "src/core/fly.cpp"
CLIMB = """// 00400100. The climb of a flyer.
void climb(World& w) {
    w.speed *= .5f;
}
"""
LAND = """// 00400200
void land(World& w) {
    w.speed = %s;
}
"""
HELPER = "void helper(World& w) {\n    w.speed = 9;\n}\n"
USES = {0x400100: {"5"}, 0x400200: {"3"}}  # climb: .5f is ours


def deviations(code, addresses):
    known = set().union(*(USES.get(a, set()) for a in addresses))
    return [n for n in ("5f", "3", "7") if n in code and n not in known], []


def functions(text):
    return {f.name: f for f in own_rules.functions(FILE, text)}


class OwnRules(unittest.TestCase):
    def judge(self, now, before=CLIMB, rows=(), program=deviations, named=()):
        v = Verdict()
        own_rules.check(v, rows, {FILE: now}, None if before is None else {FILE: before}, {"Game"}, program, named)
        return v

    def accepted(self, *judged, **how):
        """The red items of a first package, as a person accepts them by name."""
        return [dict(code=code, item=item, detail=detail) for code, items in self.judge(*judged, **how).reds.items() for item, detail in items.items()]

    def row(self, text, name, state="harmless", read="whole", reason="seen on both sides"):
        f = functions(text)[name]
        return dict(id=f.id, hash=f.hash, state=state, read=read, reason=reason)

    def test_the_stock_is_not_refused(self):
        v = self.judge(CLIMB)
        self.assertEqual(v.reds, {})
        self.assertIn("pc-not-read-whole-stock", v.greys)

    def test_a_new_function_with_a_number_of_its_own_is_red(self):
        v = self.judge(CLIMB + LAND % 7)
        self.assertIn("does not use 7", v.reds["own-rule"]["fly.cpp:land"])

    def test_a_new_function_with_the_numbers_of_the_pc_is_grey_until_read_to_the_end(self):
        now = CLIMB + LAND % 3
        v = self.judge(now)
        self.assertEqual(v.reds, {})
        self.assertIn("fly.cpp:land", v.greys["pc-not-read-whole"])
        v = self.judge(now, rows=[self.row(now, "land", "ok", "part", "")])
        self.assertIn("fly.cpp:land", v.greys["pc-not-read-whole"])
        v = self.judge(now, rows=[self.row(now, "land", "ok", "whole", "")])
        self.assertEqual((v.reds, v.greens.get("own-rule")), ({}, 1))
        self.assertNotIn("pc-not-read-whole", v.greys)

    def test_a_reason_counts_for_the_code_that_was_judged_only(self):
        now = CLIMB + LAND % 7
        rows = [self.row(now, "land")]
        self.assertEqual(self.judge(now, rows=rows).reds, {})
        v = self.judge(now.replace("speed = 7", "speed = 2 * 7"), rows=rows)
        self.assertIn("own-rule", v.reds)
        self.assertIn("fly.cpp:land", v.greys["own-rule-row-old"])

    def test_ok_does_not_excuse_a_difference(self):
        now = CLIMB + LAND % 7
        self.assertIn("own-rule", self.judge(now, rows=[self.row(now, "land", "ok")]).reds)

    def test_a_stock_function_that_changes_must_be_judged(self):
        now = CLIMB.replace("*=", "+=")
        self.assertIn("own-rule", self.judge(now).reds)
        self.assertEqual(self.judge(now, rows=[self.row(now, "climb", "fault")]).reds, {}, "it was wrong before")

    def test_a_new_fault_does_not_enter_the_stock(self):
        now = CLIMB + LAND % 7
        self.assertIn("own-rule-new-fault", self.judge(now, rows=[self.row(now, "land", "fault")]).reds)
        v = self.judge(now, CLIMB + LAND % 3, [self.row(now, "land", "fault")])
        self.assertIn("own-rule-new-fault", v.reds, "the old land did what the PC does")

    def test_a_function_that_moves_and_a_comment_that_changes_are_not_new(self):
        self.assertEqual(self.judge("int x;\n" + CLIMB.replace("a flyer", "the flyer")).reds, {})

    def test_a_native_needs_an_address_or_a_reason(self):
        table = 'const Row rows[] = {{"Game.Flyer.%s", %s}};\n'
        self.assertEqual(self.judge(CLIMB + table % ("Climb", "climb")).reds, {})
        now = CLIMB + HELPER + table % ("Rest", "helper")
        self.assertIn("Game.Flyer.Rest", self.judge(now).reds["native-without-rule"])
        self.assertEqual(self.judge(now, now).reds, {}, "it was there")
        reason = dict(id="native/Game.Flyer.Rest", hash="", state="harmless", read="part", reason="the PC body is empty")
        self.assertEqual(self.judge(now, rows=[reason]).reds, {})
        self.assertEqual(self.judge(CLIMB + HELPER + table.replace("Game.", "Other.") % ("Rest", "helper")).reds, {}, "another game")

    def test_what_was_accepted_in_the_parent_is_asked_again_though_nothing_changed(self):
        now = CLIMB + LAND % 7 + HELPER + 'const Row rows[] = {{"Game.Flyer.Rest", helper}};\n'
        named = self.accepted(now)
        self.assertEqual({(e["code"], e["item"]) for e in named}, {("own-rule", "fly.cpp:land"), ("native-without-rule", "Game.Flyer.Rest")})
        self.assertEqual(self.judge(now, now).reds, {}, "the parent alone does not tell")
        self.assertEqual(self.accepted(now, now, named=named), named)
        again = self.judge(now, now, [self.row(now, "land", "fault")], named=named)
        self.assertEqual(set(again.reds), {"own-rule-new-fault", "native-without-rule"}, "a known fault is no repair")
        repaired = now.replace("speed = 7", "speed = 3").replace("void helper", "// 00400100\nvoid helper").replace("speed = 9", "speed = 5")
        self.assertEqual(self.judge(repaired, now, named=named).reds, {})
        reason = dict(id="native/Game.Flyer.Rest", hash="", state="harmless", read="part", reason="the PC body is empty")
        self.assertEqual(self.judge(now, now, [self.row(now, "land"), reason], named=named).reds, {})

    def test_a_stock_fault_of_the_same_name_does_not_clear_an_accepted_one(self):
        other = LAND.replace("World& w", "World& w, int") % "2 * 7"
        now = CLIMB + other + LAND % 7
        named = self.accepted(now, CLIMB + other)
        self.assertEqual(len(named), 1)
        rows = [dict(id=f.id, hash=f.hash, state="fault", read="whole", reason="seen") for f in own_rules.functions(FILE, now) if f.name == "land"]
        self.assertEqual(self.judge(now, now, rows).reds, {})
        self.assertEqual(set(self.judge(now, now, rows, named=named).reds), {"own-rule-new-fault"})

    def test_an_accepted_item_that_is_not_in_the_parent_is_red(self):
        now = CLIMB + LAND % 7
        named = self.accepted(now)
        for change in (dict(detail="another text"), dict(detail="line 5, hash 0123456789ab: other"), dict(item="fly.cpp:climb"),
                       dict(code="native-without-rule", item="Game.Flyer.Rest")):
            with self.subTest(change):
                self.assertIn("parent-receipt", self.judge(now, now, named=[named[0] | change]).reds)

    def test_a_row_needs_a_known_state_and_a_reason(self):
        for change in (dict(state="fine"), dict(read="most"), dict(reason=" ")):
            with self.subTest(change):
                self.assertIn("own-rule-row", self.judge(CLIMB, rows=[{**self.row(CLIMB, "climb"), **change}]).reds)

    def test_without_the_program_only_a_judged_function_passes(self):
        now = CLIMB + LAND % 3
        self.assertIn("own-rule-unchecked", self.judge(now, program=None).reds)
        self.assertEqual(self.judge(now, rows=[self.row(now, "land", "ok")], program=None).reds, {})
        self.assertEqual(self.judge(CLIMB, program=None).reds, {})

    def test_without_a_parent_nothing_is_refused(self):
        self.assertEqual(self.judge(CLIMB + LAND % 7, None).reds, {})

    def test_the_private_part_is_read_from_the_table_of_needs(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertIsNone(own_rules.program(folder))
            (Path(folder) / "tools").mkdir()
            (Path(folder) / "tools/own_rules.py").write_text("def deviations(code, addresses):\n    return ['1'], []\n")
            self.assertEqual(own_rules.program(folder).deviations("", ()), (["1"], []))


if __name__ == "__main__":
    unittest.main()
