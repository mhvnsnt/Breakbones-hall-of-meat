import csv
import os
import sys
import tempfile
import unittest
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/difference_finder"))
import chapter_proof
import compare
import pc_calls
import pc_states
import rank

HELICOPTER = {"0122fb80", "0122f8a0", "01230990"}
REPORTS = os.environ.get("ME_DIFFERENCE_REPORTS")  # hidden.tsv made on commit ab733d27


def world(**tables):
    w = rank.World.__new__(rank.World)
    w.up, w.placed, w.reach = {}, defaultdict(Counter), defaultdict(set)
    w.missing, w.actions, w.materials = defaultdict(set), defaultdict(Counter), defaultdict(Counter)
    w.hidden, w.states = {}, {}
    vars(w).update(tables)
    return w


def topic(**fields):
    return dict({"topic": "t", "notice": "4", "state": "absent", "basis": "both", "group": "B", "player": "p", "keys": "", "proof": "x"}, **fields)


class Rank(unittest.TestCase):
    def test_a_placed_class_gives_the_chapters_and_a_hidden_function_does_not_widen_them(self):
        w = world(placed=defaultdict(Counter, {"SeqAct_X": Counter({"SP04": 2, "SP06": 1})}),
                  hidden={("Crowd", "performPhysics"): {}}, reach=defaultdict(set, {"Crowd": {"SP01", "SP02", "SP03"}}))
        rows, stale = rank.ranked(w, [topic(keys="action:SeqAct_X hidden:Crowd.performPhysics")])
        self.assertEqual((rows[0]["chapters"], rows[0]["objects"], rows[0]["score"], stale), ({"SP04", "SP06"}, 3, 32, []))

    def test_the_register_says_when_a_native_works_now(self):
        _, stale = rank.ranked(world(), [topic(keys="native:TdAI.Find")])
        self.assertEqual(stale, ["t: native:TdAI.Find has a handler now"])

    def test_a_class_handled_through_its_parent_is_named(self):
        w = world(up={"SeqAct_TdCrowdSpawner": "SeqAct_CrowdSpawner", "SeqAct_CrowdSpawner": "SeqAct_Latent"})
        found = rank.named_in_source(w, [topic(keys="class:SeqAct_TdCrowdSpawner")], ROOT)
        self.assertIn("SeqAct_CrowdSpawner", found["t"])

    def test_an_unclaimed_gap_stays_visible(self):
        w = world(missing=defaultdict(set, {"A.B": {"SP01"}, "C.D": {"SP01"}}))
        self.assertEqual([r[1] for r in rank.unjudged(w, [topic(keys="native:A.B")])], ["C.D"])


class States(unittest.TestCase):
    def test_fields_and_events_of_a_decompiled_function(self):
        text = "{ if (this->LOIDisplayEffectTime < 0.0) { (*this->vtable->vf_0F4)(FName_PlayImpactEffects.Index); } this->Flags_44 = 1; }"
        self.assertEqual(pc_states.touched(text), ({"LOIDisplayEffectTime"}, {"PlayImpactEffects"}))


class Calls(unittest.TestCase):
    def test_a_function_is_red_only_when_the_pc_calls_it_and_we_lack_it(self):
        row = lambda name, address, state: dict(zip(("class", "slot", "name", "address", "state", "missing"), ("A", "0x5b", name, address, state, "")))
        states = [row("quiet", "1", "absent"), row("ours", "2", "named"), row("lacking", "3", "absent")]
        run = [dict(zip(("class", "slot", "function", "loading", "playing", "first", "ticks"), ("B", "0x5b", f, "1", "40", "7", "20"))) for f in "23"]
        out = pc_calls.join(states, {"start": run}, 20)
        self.assertEqual([(r["group"], r["function"], r["per_second"], r["objects"]) for r in out],
                         [("red", "A.lacking", 2, "B"), ("compare", "A.ours", 2, "B"), ("grey", "A.quiet", 0, "")])


class Proof(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)

    def write(self, name, *rows):
        path = self.dir / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join("\t".join(r) for r in rows) + "\n", encoding="utf-8")
        return path

    def test_a_component_of_the_pc_finds_its_materials_in_our_cooked_level(self):
        self.write("cook/E2/scene/components.tsv", ("draw", "component", "material"), ("0", "A.Level.Actor_1.Mesh_7", "Screens.MI_Fade"), ("1", "A.Level.Actor_2.Mesh_8", "Walls.M_White"))
        self.write("cook/E2/scene/material-graph.tsv", ("draw", "reflection", "recipe_v1"),
                   ("0", "0", "graph EmissiveColor: unsupported MaterialExpressionCosine"), ("1", "1", "DiffuseColor: Timer#4=T_Runtime"))
        survey = self.write("survey.tsv", ("zone", "kind", "object", "reason"), ("SP01b E2", "material", "Walls.M_White", "diagnostic=unrepresentable-UV-or-value"),
                            ("SP02 A0", "material", "Screens.MI_Fade", "diagnostic=unrepresentable-UV-or-value"))
        cook = chapter_proof.Cook(self.dir / "cook", survey, "SP01b")
        row = {"component": "a.level.actor_1.mesh_7", "materials": "-", "radius": "50", "distance": "100"}
        self.assertEqual(cook.of(row), {"mi_fade"})
        self.assertEqual((cook.moves, cook.mirrors, set(cook.limits)), ({"mi_fade": "Cosine"}, {"m_white"}, {"m_white"}))
        self.assertEqual(list(chapter_proof.seen_by(cook, {"v1": [row], "v2": []}, lambda m, r: m & cook.moves.keys())), ["v1"])

    def test_bullets_are_counted_where_the_ammunition_goes_down(self):
        play = self.write("2026_1_Start/play.csv", ("tick,checkpoint",), ("1,-",), ("2,-",), ("3,Chase",), ("4,Chase",))
        guard = lambda tick, ammo: ("B", tick, "Bot_0", *["0"] * 18, ammo, "100", "Attack", "-", "-", "-")
        self.write("2026_1_Start/play.csv.bots", guard("1", "12"), guard("2", "10"), guard("3", "30"), guard("4", "29"))
        self.assertEqual(chapter_proof.shots([play])[0], {"Start": 2, "Chase": 1})

    def test_the_echo_changes_with_the_volume_of_the_highest_priority(self):
        head = ("class", "name", "priority", "enabled", "reverb")
        self.write("M.Office.v00.within.tsv", head, ("TdReverbVolume", "a", "1", "1", "10"), ("TdReverbVolume", "b", "2", "1", "6"), ("BlockingVolume", "c", "9", "1", "-1"))
        self.write("M.Office.v01.within.tsv", head, ("TdReverbVolume", "b", "2", "1", "6"))
        self.write("M.Chase.v00.within.tsv", head)
        self.assertEqual(chapter_proof.echoes(self.dir, ["M.Office.v00", "M.Office.v01", "M.Chase.v00"]), [("Office", "Hallway"), ("Chase", "Default")])


class Compare(unittest.TestCase):
    """Two runs of 10 seconds with one row per second."""

    def run_of(self, name, *actors):
        path = Path(self.folder.name) / name
        with open(path, "w", encoding="utf-8") as f:
            for t in range(11):
                f.write(f"T\t{t}\t{t}\t{t}.0\t0\t0\t0\t0\t0\n")
                for i, (cls, actor, at, yaw, hidden, until) in enumerate(actors):
                    if t <= until:
                        x, y, z = at(t)
                        f.write("\t".join(map(str, ("A", t, i, cls, actor, hidden, 1, 0, x, y, z, 0, yaw(t) % 65536, 0, 0, 0, 0, "-", "-", "-"))) + "\n")
        return path

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)

    def found(self, pc, ours):
        return sorted((r["question"], r["name"]) for r in compare.compare([self.run_of(f"pc{i}", *run) for i, run in enumerate(pc)], self.run_of("ours", *ours)))

    def test_each_question(self):
        still, fly, none, spin = lambda t: (0, 0, 0), lambda t: (100 * t, 0, 0), lambda t: 0, lambda t: 9000 * t
        far = lambda t: (19900 + 100 * t, 0, 0)
        pc = [("Heli", "H_0", fly, none, 0, 99), ("Cop", "C_1", still, none, 0, 99), ("Strip", "S_0", still, none, 0, 99), ("Bird", "B_0", still, none, 0, 99),
              ("Gas", "G_0", still, none, 0, 4), ("Car", "K_0", far, none, 0, 99), ("Crane", "Moving_Arc0", still, none, 0, 99)]
        ours = [("Heli", "H_0", still, none, 0, 99), ("Cop", "C_77", still, spin, 0, 99), ("Strip", "S_0", still, none, 1, 99), ("Gas", "G_0", still, none, 0, 99)]
        self.assertEqual(self.found([pc], ours), [("hidden", "S_0"), ("leaves", "G_0"), ("missing", "B_0"), ("still", "H_0"), ("turns", "C_1")])

    def test_turning_while_walking_is_not_spinning_on_the_spot(self):
        still, walk = lambda t: (0, 0, 0), lambda t: (400 * t, 0, 0)
        turn, look = lambda t: 9000 * (t % 2), lambda t: 900 * (t % 2)
        pc, ours = [("Cop", "C_0", walk, turn, 0, 99)], [("Cop", "C_9", still, turn, 0, 99)]
        self.assertEqual(self.found([pc], ours), [("spins", "C_0"), ("still", "C_0")])
        self.assertEqual(self.found([[("Cop", "C_0", still, look, 0, 99)]], ours), [("turns", "C_0")])

    def test_what_differs_between_two_pc_runs_is_no_difference(self):
        still, none = lambda t: (0, 0, 0), lambda t: 0
        one = [("Gas", "G_0", still, none, 0, 4), ("Bird", "B_0", still, none, 0, 99)]
        two = [("Gas", "G_0", still, none, 0, 99), ("Bird", "B_0", still, none, 0, 99)]
        self.assertEqual(self.found([one, two], two), [])


class Register(unittest.TestCase):
    def setUp(self):
        self.topics = {t["topic"]: t for t in rank.table(ROOT / "tools/difference_finder/topics.tsv")}

    def test_every_topic_is_complete(self):
        for t in self.topics.values():
            self.assertIn(t["state"], rank.WEIGHT, t["topic"])
            self.assertIn(t["notice"], "12345", t["topic"])
            self.assertIn(t["group"], rank.GROUPS, t["topic"])
            self.assertIn(t["basis"], ("run", "both", "source", "name"), t["topic"])
            self.assertTrue(t["player"] and t["keys"] and t["proof"], t["topic"])

    def test_a_missing_name_alone_is_not_called_absent(self):
        world = type("World", (), {"key": lambda self, key: ({"SP02", "SP08"}, 2)})()
        topic = dict(self.topics["level fail"], state="absent", basis="name")
        self.assertEqual(rank.ranked(world, [topic])[0][0]["state"], "verify")
        self.assertEqual(rank.ranked(world, [dict(topic, basis="run")])[0][0]["state"], "absent")

    def test_the_plastic_strips_are_named_by_their_group(self):
        self.assertIn("PhysXOnly", self.topics["plastic strips and other PhysX objects"]["proof"])

    def test_guards_count_where_they_are_placed_not_where_a_script_names_them(self):
        world = rank.World.__new__(rank.World)
        world.up = {}
        world.placed = {"TdBotPawn": {"SP00": 0}, "TdBotPawn_RiotCop": {"SP04": 1, "SP05": 1}, "TdBotPawnNoPhysics": {"SP09": 1}}
        world.placed = {k: rank.Counter(v) for k, v in world.placed.items()}
        self.assertEqual(world.key("kin:TdBotPawn"), ({"SP04", "SP05"}, 2))
        self.assertTrue(self.topics["riot guards"]["keys"].startswith("class:TdBotPawn_RiotCop"))

    @unittest.skipUnless(REPORTS, "ME_DIFFERENCE_REPORTS is not set")
    def test_the_helicopter_functions_come_out_as_absent(self):
        with open(Path(REPORTS) / "hidden.tsv", encoding="utf-8") as f:
            rows = {r["address"]: r for r in csv.DictReader(f, delimiter="\t") if r["address"] in HELICOPTER}
        self.assertEqual(set(rows), HELICOPTER)
        for r in rows.values():
            self.assertEqual((r["class"], r["use"], r["body"], r["quoted"]), ("TdVehicle_Helicopter", "play", "real", "0"))
        self.assertEqual(self.topics["helicopter flight"]["state"], "absent")


if __name__ == "__main__":
    unittest.main()
