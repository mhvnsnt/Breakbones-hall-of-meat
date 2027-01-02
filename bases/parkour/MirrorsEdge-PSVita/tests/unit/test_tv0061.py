"""Check TV-0061 against linked cooked graphs and native fixture witnesses."""
import collections
import json
import math
import shlex
import sys
from pathlib import Path

from test_w2_final import parity


class Graph:
    def __init__(self, text):
        self.out, self.ins, self.field, self.cls, self.levels = {}, {}, {}, {}, collections.defaultdict(list)
        for line in text.splitlines():
            _, kind, package, export, *data = shlex.split(line)
            n = package, int(export)
            if kind == "out":
                self.out[n + (data[0],)] = float(data[1]), list(zip(map(int, data[2::2]), map(int, data[3::2])))
            elif kind == "in":
                self.ins[n + (int(data[0]),)] = data[1], float(data[2]), int(data[3])
            elif kind == "field" and len(data) == 2:
                self.field[n + (data[0],)] = data[1]
            elif kind == "node":
                self.cls[n] = data[0]
            elif kind == "level":
                self.levels[n].append(data[0])

    def edges(self, p, n, pin):
        return self.out[p, n, pin][1]

    def assert_pin(self, p, n, pin, want, exact=True):
        got = self.edges(p, n, pin)
        expect = [tuple(x) if isinstance(x, (list, tuple)) else (x, 0) for x in want]
        if not exact:
            got = [x for x in got if x in expect]
        assert got == expect, (p, n, pin, got, expect)

    def assert_eq(self, p, n, value, targets):
        assert self.field[p, n, "ValueB"] == str(value)
        self.assert_pin(p, n, "A == B", targets)

    def assert_field(self, p, n, key, value):
        got = self.field[p, n, key]
        assert got == str(value), (p, n, key, got, value)


H1, S1, H2, S2, C2, S3, N3, S4, N4, A, AN, P = (
    "SMELT_01_NPC_H", "SMELT_01_S", "SMELT_02_NPC_H", "SMELT_02_S", "SMELT_02_NPC_C",
    "SMELT_03_S", "SMELT_03_NPC", "SMELT_04_S", "SMELT_04_NPC", "ASSEM_01_S", "ASSEM_NPC", "P")


def verify(g, case, witnesses, manifest):
    id = case["id"]
    x, y = case["inputs"], case["expected"]
    pin, eq, field = g.assert_pin, g.assert_eq, g.assert_field
    if id.startswith("S01-"):
        pin(S1, x["bridge_touch"], "Touched", [y["matinee"]], False)
        pin(S1, y["matinee"], "Wake_Eyepot", [2437]); pin(S1, y["matinee"], "Skipped", [2438])
        field(S1, 2437, "EventName", "Wake_Eyepot"); field(S1, 2438, "EventName", "Eyepotspawn_Skipped")
        pin(H1, 2762, "Out", y["wake_spawn"]); pin(H1, 2756, "Out", y["skipped_fallback"])
        pin(H1, 2788, "Touched", [y["early_eyepot_input"]]); pin(H1, 2760, "Out", [2653])
    elif id.startswith(("S02-", "S03-", "S04-")):
        eq(x["package"], x["increment"], x["equality"], x["ordered_targets"])
        for n in x["sources"]: pin(H1, n, x["source_pin"], [x["increment"]], False)
        if "spawn" in y:
            pin(H1, 2789, "Touched", [(2391, 1)]); pin(H1, 2763, "Out", y["spawn"])
            pin(H1, 2391, "Round 2 Complete", [])
    elif id.startswith("S05-"):
        sender, _ = g.edges(S2, 3194, x["matinee_event"])[0]
        field(S2, sender, "EventName", y["broadcast"])
        field(H2, y["npc_receiver"], "EventName", y["broadcast"])
        pin(H2, y["npc_receiver"], "Out", [y["spawn"]])
    elif id.startswith("S06-"):
        eq(H2, y["counter"], len(x["events"]), [y["finish"]])
        for n in x["events"]: pin(H2, n, "NPC Dead", [y["counter"]], False)
        receiver, save = y["hot_checkpoint"]
        field(P, receiver, "EventName", y["send"]); pin(P, receiver, "Out", [save])
        assert g.out[P, receiver, "Out"][0] == y["checkpoint_output_delay_s"]
        pin(S2, 3277, "Out", y["cool_controls"])
    elif id.startswith("S07-"):
        field(S2, y["activate"], "Originator", x["context_originator"])
        pin(S2, y["activate"], "Out", [y["enable_cold_volume"]], False)
        pin(S2, y["enable_cold_volume"], "Out", [y["wait"]]); pin(S2, y["wait"], "Finished", y["once_visible"])
        field(S2, 3166, "EventName", y["hot_unload_event"]); pin(S2, 3192, "Out", [y["quench_matinee"]], False)
        pin(S2, y["quench_matinee"], "Completed", [3168], False)
        field(S2, 3168, "EventName", y["then_send"]); field(C2, y["cold_receiver"], "EventName", y["then_send"])
    elif id.startswith("S08-"):
        assert g.out[C2, x["activation"], "Out"][0] == y["output_delay_s"]
        pin(C2, x["activation"], "Out", [5104, 5101]); pin(C2, 5104, "Out", [y["hive_matinees"][0]])
        pin(C2, 5101, "Out", [y["hive_matinees"][1]])
        assert g.ins[C2, 5060, 0][1] == y["second_matinee_input_delay_s"]
        pin(C2, 5043, "Out", [y["grunt_spawn"]]); eq(C2, 5177, y["equality"], [y["finish"]])
        for n, label in y["input_events"]: pin(C2, n, label, [5177], False)
    elif id.startswith("S09-"):
        n = x["activated_switch"]
        assert g.cls[C2, n] == "Engine.SeqAct_RandomSwitch"
        assert sum(p == C2 and e == n for p, e, label in g.out) == y["modulus"]
        for i, links in enumerate(y["branches"], 1): pin(C2, n, f"Link {i}", links)
    elif id.startswith("S10-"):
        for n in x["counters"]: pin(C2, n, "A == B", [5178], False)
        eq(C2, 5178, y["exact_value"], [y["finish"]])
        assert g.ins[C2, y["finish"], 0][1] == y["finish_input_delay_s"]
    elif id.startswith("S11-"):
        pin(S2, x["touch"], "Touched", [3264]); pin(S2, 3264, "False", y["on_false"])
        pin(S2, 3264, "True", y["on_true"]); pin(P, 503, "Finished", [y["teleport_action"]], False)
        pin(P, y["teleport_action"], "Out", [y["after_teleport_wait"]], False)
    elif id.startswith("S12-"):
        for key in ("activated", "deactivated"):
            event, gate = y[key]; field(S3, event, "Originator", x["pressure_pad"]); pin(S3, event, "Out", [gate])
        mat, gate, sender = y["reverse_finish"]
        pin(S3, mat, "Reversed", [gate]); pin(S3, gate, "Out", [sender]); pin(S3, x["far_platform_touch"], "Touched", y["trap_gate_order"])
        pin(P, 690, "Out", [y["checkpoint"]]); field(P, 472, "EventName", y["on_saved"])
    elif id.startswith("S13-"):
        pin(N3, x["initial_touch"], "Touched", y["touch_releases"])
        pin(N3, x["checkpoint_input"], "Out", y["checkpoint_spawns"])
        eq(N3, 2724, 1, y["first_death_releases_eyepot_and_draws"])
        for i, dest in enumerate(y["select_one"], 1): pin(N3, 2685, f"Link {i}", [dest])
        eq(N3, 2725, 1, [2726]); eq(N3, 2726, 5, [2637]); pin(N3, 2518, "Out", [2519])
    elif id.startswith("S14-"):
        pin(N4, x["waste_activation"], "Out", [[n, 0] for n, _ in y["starters"]])
        for n, repl in y["replacement_by_death"]: pin(N4, n, "NPC Dead", [repl], False)
        pin(S4, x["separate_eyepot_touch"], "Touched", [y["eyepot_intro"]], False)
        pin(N4, 3858, "Out", [[n, i] for n, i, _ in y["eyepot_inputs"]])
        eq(N4, 3827, y["threshold"], [y["finish"], y["upper_done"]])
    elif id.startswith("S15-"):
        pin(N4, x["first"], "NPC Dead", [y["once_gate"]], False)
        pin(N4, x["alternate_touch"], "Touched", [y["once_gate"]]); pin(N4, y["once_gate"], "Out", [y["second"]])
        eq(N4, y["normal_counter"], 2, [y["shared_once_finish_gate"]])
        pin(N4, y["kill_event_receiver"], "Out", [y["shared_once_finish_gate"]], False)
        pin(N4, y["shared_once_finish_gate"], "Out", [y["finish"]]); field(N4, y["shared_once_finish_gate"], "AutoCloseCount", 1)
    elif id.startswith("S16-"):
        pin(N4, x["touch"], "Touched", [(3294, 2)]); pin(N4, 3866, "Out", y["spawn"])
        eq(N4, y["counter"], y["equality"], [y["finish"]])
    elif id.startswith("S17-"):
        pin(N4, x["touch"], "Touched", [(3294, 3)]); pin(N4, 3864, "Out", y["start"])
        for n in y["destroyed_sources"]: pin(N4, n, "Destroyed", [y["counter"]], False)
        eq(N4, y["counter"], len(y["destroyed_sources"]), [y["finish"]])
    elif id.startswith("S18-"):
        field(S4, y["first_events"][0], "Originator", x["first_valve"])
        pin(S4, y["first_events"][0], "Out", [3875, 3803, 3800], False); pin(S4, 3803, "Out", [3801], False)
        field(S4, 3957, "Originator", x["second_valve"]); pin(S4, 3957, "Out", [y["second_matinee"]], False)
        field(S4, y["switch_destroyed_event"], "Originator", x["switch"])
        pin(S4, y["switch_destroyed_event"], "Out", [y["platform_matinee"]], False)
        field(S4, y["platform_matinee"], "PlayRate", y["platform_play_rate"])
    elif id.startswith("U"):
        event = int(id[1:]); toggle, target = y["turn_off"]
        field(P, event, "EventName", x["event"]); pin(P, event, "Out", [(toggle, 1)])
        assert g.ins[P, toggle, 1][1] == y["input_delay_s"]
        pin(P, toggle, "Out", [(y["unload_action"], 1)]); assert "Chapter1_W2_" + y["level"] in g.levels[P, y["unload_action"]]
    elif id.startswith("A01-"):
        for actor, event, spawn in zip(x["destroyed_origins"], y["events"], y["spawns"]):
            field("ASSEM_In_S", event, "Originator", actor); pin("ASSEM_In_S", event, "Out", [spawn], False)
    elif id.startswith("A02-"):
        pin("Cin_1101", x["cin_1101_completed"], "Completed", [353], False); field("Cin_1101", 353, "EventName", y["event"])
        for n, t in zip(y["steps"], y["steps"][1:]):
            assert any(t == dest for (p, e, _), (_, es) in g.out.items() if p == P and e == n for dest, _ in es)
        pin(P, y["steps"][-1], "Out", [y["checkpoint_entry"]], False)
    elif id.startswith("A03-"):
        pin(A, x["matinee_spawn_event"], "Spawn", [486]); field(A, 486, "EventName", y["normal_send"])
        field(A, 489, "EventName", y["fallback_send"]); field(A, 95, "FSCommand", x["fscommand"])
        for label in ("Success", "Failed"): pin(A, 94, label, [489], False)
        for n in (3172, 3176): pin(AN, n, "Out", [y["merge_gate"]])
        field(AN, y["merge_gate"], "AutoCloseCount", 1)
    elif id.startswith("A04-"):
        for n, input, delay in y["immediate_target_and_input_delay"]:
            pin(AN, x["start"], "Finished" if x["start"] == 3094 else "Out", [(n, input)], False)
            assert math.isclose(g.ins[AN, n, input][1], delay)
        if y["deferred_three_seconds"]:
            pin(AN, 3093, "Finished", y["deferred_three_seconds"]); field(AN, 3093, "Duration", 3)
        counter = {3:3157, 2:3158, 5:3159}[y["equality"]]
        for n in y["sources"]: pin(AN, n, "NPC Dead", [counter], False)
        eq(AN, counter, y["equality"], [y["finish"]]); assert g.ins[AN, y["finish"], 0][1] == y["finish_input_delay_s"]
    elif id.startswith("A05-"):
        assert g.cls[AN, x["platform3_finish"]] == "Engine.SeqAct_FinishSequence"
        pin(A, 529, "Out", [494, y["outro_plays"], 521])
        assert g.cls[A, 494] == "Engine.SeqAct_FinishSequence"
        pin(A, 539, "HatterIdleOff", [(y["stop_hatter_idle"], 2)])
        pin(A, y["outro_plays"], "Completed", [y["after_outro_destroy"]], False)
        field(A, 488, "EventName", y["checkpoint_remote"]); pin(P, 691, "Out", [y["save_action"]])
    elif id.startswith("A06-"):
        switch, *actions = y["switch_destroyed"]; ctx, *context = y["context_use"]
        field("ASSEM_02_S", switch, "Originator", x["aim_switch"]); pin("ASSEM_02_S", switch, "Out", actions)
        field("ASSEM_02_S", ctx, "Originator", x["context"]); pin("ASSEM_02_S", ctx, "Out", context)
    elif id.startswith("A07-"):
        pin("ASSEM_03_S", x["touch"], "Touched", [y["respawn_action"]]); field("ASSEM_03_S", y["respawn_action"], "DeathType", 2)
    elif id.startswith("T01-"):
        p = "Cin_1102"; m1, m2, movie = y["stages"]
        field(p, x["touch"], "Originator", x["originator"]); pin(p, x["touch"], "Touched", [m1], False)
        pin(p, m1, "Completed", [m2], False); pin(p, m2, "Completed", [movie], False)
        assert (movie, 0) not in g.edges(p, m2, "Skipped")
        field(p, movie, "MovieName", y["movie"])
        for label in ("Finished", "Skipped"): pin(p, movie, label, [y["both_movie_terminals_signal"]])
    elif id.startswith("T02-"):
        r, completed, save, delay, chapter = y["sequence"]
        field(P, r, "EventName", x["received"]); pin(P, r, "Out", [completed]); field(P, completed, "ChapterName", 0)
        pin(P, completed, "Out", [(save, y["save_pin"])]); pin(P, save, "Out", [])
        pin(P, save, y["next_after"], [delay]); field(P, delay, "Duration", y["authored_delay_s"])
        pin(P, delay, "Finished", [chapter]); field(P, chapter, "LoadChapterName", y["load_chapter_index"])
        assert f"map {y['map']} / {y['chapter_record']} index {y['load_chapter_index']}" in witnesses("finished")
    elif id.startswith("T03-"):
        field(A, 529, "EventName", x["event"]); field(A, 488, "EventName", y["scripted_checkpoint"])
        assert "no chapter travel" in witnesses("assembly")
    elif id.startswith(("T04-", "T05-", "T06-")):
        lane = {"T04": "invalid", "T05": "skipped", "T06": "finished"}[id[:3]]
        trace = witnesses(lane)
        assert f"w2final witness {lane} " in trace
        if lane == "invalid":
            # Out is the first cooked connector, not an impulse on an invalid
            # call. The native contract gates Out on a valid backend/name.
            assert ("Cin_1102", 1313, y["first_output"]) in g.out
            assert 'SeqAct_PlayBinkMovie_2 [Main_Sequence] [0] "Out"' not in trace
    elif id.startswith(("W01-", "W02-", "W03-", "W04-", "W05-", "W06-", "W07-")):
        assert "w2final witness aim " in witnesses("aim")
        if id.startswith("W07-"): assert "material slots 0/2" in witnesses("aim")
    elif id.startswith("W08-"):
        for text, value in zip(x["scope"], y["damage_limits"]):
            pkg, n = text.split(":"); field(pkg, int(n), "DamageLimit", value); field(pkg, int(n), "HealthStep", y["health_step"])
    elif id.startswith("I01-"):
        placed = manifest["factories"]
        assert len(placed) == y["placed_actions"]
        for f in placed:
            assert "ActorFactory" in g.cls[f["package"][12:], f["action_export"]]
        paths = {f["archetype"]["path"] for f in placed}
        assert len(paths) == y["distinct_named_archetypes"]
        assert any("menacingruin" in path.lower() for path in paths) == y["menacing_ruin_factory"]
        assert len({f["family"] for f in placed}) == y["families"]
        assert manifest["sphinx_event_packages"] == y["sphinx_event_packages"]
        assert len(manifest["sphinx_action_classes"]) == y["sphinx_action_classes"]
    else:
        raise AssertionError(f"unhandled vector {id}")


def main(exe, vectors, manifest):
    graph = Graph(parity(exe, "graph"))
    cases = json.loads(Path(vectors).read_text(encoding="utf-8-sig"))["cases"]
    inventory = json.loads(Path(manifest).read_text(encoding="utf-8-sig"))
    cache = {}
    def witnesses(lane):
        if lane not in cache: cache[lane] = parity(exe, lane)
        return cache[lane]
    failed = []
    assert len(cases) == 52
    for case in cases:
        try:
            verify(graph, case, witnesses, inventory)
            print(f'TV-0061 {case["id"]} PASS retained NRM1')
        except (AssertionError, KeyError) as error:
            failed.append(case["id"])
            print(f'TV-0061 {case["id"]} FAIL {error!r}')
    assert not failed, failed


if __name__ == "__main__":
    main(*sys.argv[1:])
