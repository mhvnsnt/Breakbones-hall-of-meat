"""The gate of the table of needs on small made-up tables: each fault is red for its own reason."""
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gates import needs  # noqa: E402
from gates.verdict import Verdict  # noqa: E402

HIDDEN = """class\tpackage\troot\tslot\tname\tuse\taddress\tbytes\tbody\tquoted\tnamed
Flyer\tGame\tActor\t0x01\tTickSpecial\tplay\t000000a1\t90\treal\t0\t2
Flyer\tGame\tActor\t0x02\tvf_008\tplay\t000000a2\t6\tempty\t0\t0
Flyer\tGame\tActor\t0x03\tCheckForErrors\tedit\t000000a3\t80\treal\t0\t0
Voice\tGame\tObject\t0x04\tvf_010\tplay\t000000a4\t80\treal\t0\t0
"""
CALLS = """group\tstate\tfunction\taddress\tstarts\tper_second\tloading\tfirst\tobjects\tmissing
red\tpart\tFlyer.TickSpecial\t000000a1\t7\t30.5\t0\t1\tFlyer\t-
red\t-\tFlyer.vf_008\t000000a2\t7\t2\t0\t1\tFlyer\t-
"""
COMMIT = "a" * 40
ENGINE = 'void fly() { Thrust += Speed; note_once("wing " + name + " missing"); }\n'


def git(folder, *words):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-C", str(folder), *words], check=True, capture_output=True)


class Needs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        """git is slow to start, so the clean sample is made once and each test takes a copy."""
        cls.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.make(cls("make"))

    def setUp(self):
        self.dir = Path(self.tmp.name) / self.id()
        shutil.copytree(Path(self.tmp.name) / "clean", self.dir)
        self.places()
        self.rows = {r["id"]: r for r in needs.read_table(self.table / "states.tsv")}

    def places(self):
        self.table, self.finder, self.src = (self.dir / n for n in ("needs", "finder", "src"))

    def make(self):
        self.dir = Path(self.tmp.name) / "clean"
        self.places()
        for d in (self.table, self.finder, self.src / "src/core", self.src / "docs/engine"):
            d.mkdir(parents=True)
        for name, text in {"hidden": HIDDEN, "calls": CALLS, "natives": "native\tuses\n", "gaps": "native\tMap\tGame.Flyer.Land\t-\n"}.items():
            (self.finder / f"{name}.tsv").write_text(text)
        (self.src / "docs/KNOWN_DIVERGENCES.md").write_text("| Topic | Now |\n|---|---|\n| **Fog** | none |\n")
        (self.src / "docs/engine/one.md").write_text("---\ntitle: One\nstatus: kept\n---\ntext\n")
        self.engine(ENGINE)
        git(self.src, "init", "-q")
        self.commit(self.src)
        git(self.table, "init", "-q")
        self.rows = {r["id"]: r for r in (
            dict(id="pc/000000a1", name="Flyer.TickSpecial", state="named", touches="Speed Thrust"),
            dict(id="note/wing * missing", name="src/core/engine.cpp", state="open"))}
        self.save()
        self.commit(self.table)

    def commit(self, folder):
        git(folder, "add", "-A")
        git(folder, "commit", "-qm", "x")

    def engine(self, text):
        (self.src / "src/core/engine.cpp").write_text(text)

    def save(self):
        needs.write_states(self.table / "states.tsv", self.rows.values())

    def check(self, parent="HEAD"):
        return needs.check(self.table, needs.Data(self.finder, self.finder), self.src, parent, ["fight"], self.dir / "joined.tsv")

    def reds(self, *codes):
        v = self.check()
        self.assertEqual(sorted(v.reds), sorted(codes), v.reds)
        self.assertEqual(v.code, 1)
        return v

    def test_clean_sample_has_no_red_and_what_nobody_compared_is_grey(self):
        v = self.check()
        self.assertEqual((v.reds, v.code), ({}, 0))
        self.assertIn("pc/000000a1", v.greys["called-not-compared"])
        self.assertIn("pc/000000a4", v.greys["never-called-in-our-runs"])
        self.assertLessEqual({"native/Game.Flyer.Land", "divergence/Fog"}, set(v.greys["open"]))

    def test_the_most_called_need_comes_first(self):
        self.rows["pc/000000a1"]["state"] = "part"
        self.save()
        self.commit(self.table)
        self.check()
        self.assertIn("pc/000000a1", (self.dir / "joined.tsv").read_text().split("\n")[1])

    def test_a_note_without_a_row_is_red(self):
        self.engine(ENGINE + 'void land() { note_once("wheels are not drawn"); }\n')
        self.assertIn("note/wheels are not drawn", self.reds("note-without-row").reds["note-without-row"])

    def test_a_stop_string_without_a_row_is_red(self):
        self.engine(ENGINE + 'void land() { stop(action, "cannot (yet) land " + where); }\n')
        self.assertIn("note/cannot (yet) land *", self.reds("note-without-row").reds["note-without-row"])

    def test_a_state_that_falls_in_the_table_is_red(self):
        self.rows["pc/000000a1"]["state"] = "part"
        self.save()
        self.reds("state-falls")

    def test_a_state_falls_when_its_code_goes(self):
        self.engine(ENGINE.replace("Thrust += Speed; ", ""))
        self.assertIn("Speed Thrust", self.reds("state-falls").reds["state-falls"]["pc/000000a1"])

    def test_a_row_that_disappears_is_red_even_when_committed(self):
        del self.rows["pc/000000a1"]
        self.save()
        self.reds("id-gone")
        self.commit(self.table)
        self.reds("id-gone")

    def test_one_more_vita_conditional_is_red_until_accepted(self):
        self.engine("#ifdef __vita__\n#endif\n" + ENGINE)
        self.reds("vita-conditionals")
        self.rows["v"] = dict(id="vita/src/core/engine.cpp", name="cores", state="accepted", proof="owner:23 Dec", note="1")
        self.save()
        self.assertEqual(self.check().reds, {})

    def test_a_host_check_needs_its_header(self):
        check = "#if ME_HOST_CHECKS\n#endif\n" + ENGINE
        self.engine(check)
        self.reds("host-checks-header")
        self.engine('#include "host_checks.h"\n' + check)
        self.assertEqual(self.check().reds, {})

    def test_without_a_parent_the_conditionals_are_grey(self):
        self.assertIn("no-parent", self.check(parent=None).greys)

    def test_not_needed_is_verified(self):
        for address, reason, bad in (("a2", "empty-body", {"not-needed-but-called"}), ("a3", "editor", set()), ("a4", "empty-body", {"reason-not-verified"}),
                                     ("a4", "never called", {"reason-not-verified"}), ("a4", "stripped", {"reason-not-verified"}), ("ff", "stripped", set()),
                                     ("a1", "editor", {"reason-not-verified", "not-needed-but-called", })):
            with self.subTest(address=address, reason=reason):
                key, old = "pc/000000" + address, dict(self.rows)
                self.rows[key] = dict(id=key, name="x", state="not-needed", reason=reason)
                self.save()
                self.assertEqual(set(self.check().reds), bad)
                self.rows = old

    def test_a_comparison_must_name_a_scene_that_runs(self):
        self.rows["pc/000000a1"].update(state="compared", proof="compare:fight")
        self.save()
        self.assertEqual(self.check().reds, {})
        self.rows["pc/000000a1"]["proof"] = "compare:other"
        self.save()
        self.reds("proof-unknown", "state-without-proof")

    def test_the_table_has_no_remote_no_double_and_no_unknown_state(self):
        git(self.table, "remote", "add", "origin", "https://example.org/x")
        self.reds("needs-remote")
        git(self.table, "remote", "remove", "origin")
        self.rows["b"] = dict(self.rows["note/wing * missing"])
        self.rows["c"] = dict(id="case/x", state="fine")
        self.save()
        self.reds("id-twice", "state-unknown")

    # ---------------------------------------------------- red items that a person accepted by name

    def named(self, item="note/wheels are not drawn", **change):
        return dict(commit=COMMIT, code="note-without-row", item=item, detail="src/core/engine.cpp:2", reason="off in this package", repair="me/wheels",
                    by="owner", date="2026-12-24") | change

    def configured(self, *entries, faults=("wheels are not drawn",), commit=COMMIT):
        """The check as release.py asks for it, on an engine that says each of `faults` and has a row for none."""
        self.engine(ENGINE + "".join(f'void f{n}() {{ note_once("{f}"); }}\n' for n, f in enumerate(faults)))
        data = self.dir / "data"
        if not data.is_dir():
            shutil.copytree(self.table, data / "needs")
            for name in ("difference-finder", "campaign-scan"):
                shutil.copytree(self.finder, data / "reports" / name)
        return self.release(accepted=list(entries), commit=commit, **self.receipt())

    def receipt(self, *entries, **change):
        """What the configuration says of the parent, the last commit of the engine, that was released with `entries`."""
        head = subprocess.run(["git", "-C", str(self.src), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        path = self.dir / "receipt.json"
        path.write_text(json.dumps(dict(commit=head, accepted_by_name=list(entries)) | change))
        return dict(parent="HEAD", parent_receipt=str(path))

    def release(self, commit=COMMIT, **needs_keys):
        return needs.from_config({"needs": {"data": str(self.dir / "data"), **needs_keys}}, {}, self.src, commit)

    def test_an_item_accepted_by_name_is_shown_apart_and_never_green(self):
        without, v, said = self.configured(), self.configured(self.named()), []
        self.assertEqual(set(without.reds), {"note-without-row"})
        self.assertEqual((v.reds, v.code), ({}, 0))
        self.assertEqual((v.greens, v.greys), (without.greens, without.greys))
        v.show(said.append, limit=0)
        self.assertIn("NAMED accepted-by-name 1", said)
        self.assertRegex("\n".join(said), "wheels are not drawn: .*Accepted by owner on 2026-12-24: off in this package. Repair: me/wheels")
        self.assertRegex(said[-1], "^0 red, 1 accepted by name, ")
        v.merge(self.configured(self.named()))
        self.assertEqual(len(v.accepted), 2)

    def test_an_acceptance_for_another_commit_changes_nothing(self):
        for now in ("b" * 40, None):
            v = self.configured(self.named(), commit=now)
            self.assertEqual((set(v.reds), v.accepted), ({"acceptance-other-commit", "note-without-row"}, []))

    def test_an_acceptance_of_another_item_or_code_changes_nothing(self):
        for change in (dict(item="note/wheels"), dict(item="note/wheels are not drawn "), dict(code="state-falls")):
            v = self.configured(self.named(**change))
            self.assertEqual((set(v.reds), v.accepted), ({"acceptance-unused", "note-without-row"}, []))

    def test_an_acceptance_that_is_not_whole_changes_nothing(self):
        for key in needs.NAMED:
            for value in ("", " ", None, 7):
                with self.subTest(key=key, value=value):
                    v = self.configured(self.named(**{key: value}))
                    self.assertEqual((set(v.reds), v.accepted), ({"acceptance-not-whole", "note-without-row"}, []))
        for entry in (self.named(commit=COMMIT[:8]), self.named(date="24 Dec"), self.named(date="20261224"), self.named(date="2999-01-01"), self.named(until="2027-01-01"), "note/wheels are not drawn"):
            self.assertEqual(set(self.configured(entry).reds), {"acceptance-not-whole", "note-without-row"})

    def test_one_fault_that_nobody_named_stays_red_beside_named_ones(self):
        faults = ("wheels are not drawn", "brakes are not heard", "doors stay open")
        v = self.configured(self.named(), self.named("note/doors stay open", detail="src/core/engine.cpp:4"), faults=faults)
        self.assertEqual({c: set(i) for c, i in v.reds.items()}, {"note-without-row": {"note/brakes are not heard"}})
        self.assertEqual((v.code, len(v.accepted)), (1, 2))

    def test_an_acceptance_that_nothing_needs_any_more_is_red(self):
        v = self.configured(self.named(), self.named("note/doors stay open"))
        self.assertEqual((set(v.reds), len(v.accepted)), ({"acceptance-unused"}, 1))
        self.assertEqual(set(self.configured(self.named(), faults=()).reds), {"acceptance-unused"})
        self.assertEqual(set(self.configured(self.named(), self.named()).reds), {"acceptance-twice"})

    def test_an_acceptance_holds_only_for_what_the_gate_said(self):
        v = self.configured(self.named(detail="src/core/engine.cpp:9"))
        self.assertEqual((set(v.reds), v.accepted), ({"acceptance-other-detail", "note-without-row"}, []))

    def test_a_second_fault_of_the_same_name_is_not_hidden(self):
        """Two functions of one name in a file are one item: an entry for the first one must not take both."""
        first, second = "line 2, hash a: the PC function does not use 7", "line 9, hash b: the PC function does not use 999"
        entry = self.named("a.cpp:build", code="own-rule", detail=first)
        for details, red in (((first,), set()), ((first, second), {"own-rule", "acceptance-other-detail"}), ((second,), {"own-rule", "acceptance-other-detail"})):
            v = Verdict()
            for detail in details:
                v.red("own-rule", "a.cpp:build", detail)
            needs.accept(v, [entry], COMMIT)
            self.assertEqual((set(v.reds), len(v.accepted)), (red, 0 if red else 1))
        both = Verdict()
        for detail in (first, second, first):
            both.red("own-rule", "a.cpp:build", detail)
        self.assertEqual(both.reds, {"own-rule": {"a.cpp:build": first + "; " + second}})

    def test_what_was_accepted_in_the_parent_is_red_again_until_it_is_repaired(self):
        """Each of these compares with what was there before, so without the receipt of the parent it is seen once only."""
        self.configured(faults=())
        table = self.table = self.dir / "data/needs"
        good = (table / "states.tsv").read_text()
        self.engine("#ifdef __vita__\n#endif\n" + ENGINE)
        self.rows["pc/000000a2"] = dict(id="pc/000000a2", name="Flyer.vf_008", state="named")
        self.save()
        self.commit(table)
        self.rows["pc/000000a2"]["state"] = "part"
        del self.rows["pc/000000a1"]
        self.save()
        first = self.release(**self.receipt())
        self.assertEqual(set(first.reds), {"id-gone", "state-falls", "vita-conditionals"})
        named = [self.named(item, code=code, detail=detail) for code, items in first.reds.items() for item, detail in items.items()]
        self.assertEqual(self.release(accepted=named, **self.receipt()).reds, {})
        self.commit(self.src)
        for n in (1, 2):  # the gate looks at one change of the table only
            (table / "states.tsv").write_text((table / "states.tsv").read_text() + f"case/{n}\tcase\topen\t\t\t\t\n")
            self.commit(table)
        self.assertEqual(self.release(**self.receipt()).reds, {}, "nothing changed, so the parent alone does not tell")
        self.assertEqual(self.release(**self.receipt(*named)).reds, first.reds)
        self.engine(ENGINE)
        (table / "states.tsv").write_text(good + "pc/000000a2\tFlyer.vf_008\tnamed\t\t\t\t\n" + "".join(f"case/{n}\tcase\topen\t\t\t\t\n" for n in (1, 2)))
        self.assertEqual(self.release(**self.receipt(*named)).reds, {})

    def asked_again(self, state, engine=ENGINE, **entry):
        """The red items of a release on a parent with one accepted fall, when the row of the function has `state` now, or is gone."""
        table = self.table = self.dir / "data/needs"
        self.engine(engine)
        if state:
            self.rows["pc/000000a1"] = dict(id="pc/000000a1", name="Flyer.TickSpecial", state=state, touches="Speed Thrust")
        else:
            self.rows.pop("pc/000000a1", None)
        for n in ("1", "2"):  # two changes of the table, so that its own last one shows no fall
            self.rows["case/0"] = dict(id="case/0", name="n", state="open", note=n)
            self.save()
            git(table, "commit", "-aqm", "x", "--allow-empty")
        return self.release(**self.receipt(self.named("pc/000000a1", **entry))).reds

    def test_a_fall_is_repaired_at_the_state_that_it_fell_from(self):
        self.configured(faults=())
        one, gone = "Flyer.TickSpecial: named to part", "Flyer.TickSpecial: named to gone"
        two = one + "; Flyer.TickSpecial: part to absent, src no longer names Speed"
        less = ENGINE.replace("Thrust += Speed; ", "Thrust += 1; ")
        for detail in (one, two):
            fall = dict(code="state-falls", detail=detail)
            self.assertEqual(self.asked_again("part", less, **fall), {"state-falls": {"pc/000000a1": one}})
            self.assertEqual(self.asked_again("named", **fall), {})
        self.assertEqual(self.asked_again(None, code="state-falls", detail=one), {"id-gone": {"pc/000000a1": gone}})
        self.assertEqual(self.asked_again(None, code="id-gone", detail=gone), {"id-gone": {"pc/000000a1": gone}})
        self.assertEqual(set(self.asked_again("open", code="id-gone", detail=gone)), {"state-falls"}, "back, but not as it was")
        self.assertEqual(self.asked_again("named", code="id-gone", detail=gone), {})

    def test_a_fall_over_two_packages_keeps_the_first_state(self):
        self.configured(faults=())
        absent = ENGINE.replace("Thrust += Speed; ", "")
        second = self.asked_again("part", absent, code="state-falls", detail="Flyer.TickSpecial: named to part")
        self.assertIn("part to absent", second["state-falls"]["pc/000000a1"])
        third = self.asked_again("part", ENGINE.replace("Thrust += Speed; ", "Thrust += 1; "), code="state-falls", detail=second["state-falls"]["pc/000000a1"])
        self.assertEqual(third, {"state-falls": {"pc/000000a1": "Flyer.TickSpecial: named to part"}})

    def test_an_accepted_item_that_cannot_be_asked_again_is_red_and_nobody_can_accept_that(self):
        self.configured(faults=())
        for code, item, detail in (("state-falls", "pc/000000a1", "it fell"), ("id-gone", "pc/000000a1", "Flyer.TickSpecial"),
                                   ("vita-conditionals", "src/core/none.cpp", "0 before, 1 now. text"), ("own-rule", "a.cpp:build", "line 2, hash 0a: text"),
                                   ("native-without-rule", "Game.Flyer.Rest", "text"), ("a-later-code", "x", "text")):
            with self.subTest(code):
                where = self.receipt(self.named(item, code=code, detail=detail))
                v = self.release(**where)
                self.assertEqual(set(v.reds), {"parent-receipt"})
                taken = [self.named(i, code="parent-receipt", detail=d) for i, d in v.reds["parent-receipt"].items()]
                self.assertEqual(set(self.release(accepted=taken, **where).reds), {"acceptance-unused", "parent-receipt"})

    def test_a_release_names_its_parent_or_a_person_says_that_it_has_none(self):
        self.configured(faults=())
        v = self.release()
        self.assertEqual(set(v.reds), {"no-parent"})
        first = self.named("config", code="no-parent", detail=v.reds["no-parent"]["config"], reason="the first release of a game")
        self.assertEqual(self.release(accepted=[first]).reds, {})
        self.assertEqual(self.release(commit=None).reds, {})

    def test_a_release_needs_the_receipt_of_its_parent(self):
        self.configured(faults=())
        whole = self.receipt()
        broken = self.dir / "broken.json"
        broken.write_text("{")
        for change in (dict(parent_receipt=None), dict(parent_receipt=str(self.dir / "none.json")), dict(parent_receipt=str(broken))):
            self.assertEqual(set(self.release(**whole | change).reds), {"parent-receipt"}, change)
        self.assertEqual(set(self.release(**self.receipt(commit="b" * 40)).reds), {"parent-receipt"})
        self.assertEqual(set(self.release(**self.receipt({"item": "a.cpp:build"})).reds), {"parent-receipt"}, "an item without its text")
        v = self.release(commit=None, parent="HEAD")
        self.assertEqual((v.reds, list(v.greys["parent-receipt"])), ({}, ["HEAD"]), "a check by hand between two packages")

    def test_a_bad_acceptance_cannot_be_accepted(self):
        v = self.configured(self.named(commit="b" * 40), self.named("1 note-without-row note/wheels are not drawn", code="acceptance-other-commit"))
        self.assertEqual((set(v.reds), v.accepted), ({"acceptance-other-commit", "acceptance-unused", "note-without-row"}, []))


if __name__ == "__main__":
    unittest.main()
