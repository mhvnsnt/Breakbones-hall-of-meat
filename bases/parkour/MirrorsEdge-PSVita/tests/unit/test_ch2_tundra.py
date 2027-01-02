"""Verify the lab vectors using reflected retail graphs and live cooked actions."""
import hashlib
import json
import math
import os
import shlex
import subprocess
import sys
import tempfile
from collections import defaultdict


class Graph:
    def __init__(self, output):
        self.rows = defaultdict(list)
        for line in output.splitlines():
            if line.startswith("graph "):
                _, kind, package, export, *data = shlex.split(line)
                self.rows[kind, package, int(export)].append(data)
        assert self.rows

    def rows_at(self, kind, package, export):
        return self.rows[kind, package, export]

    def out(self, p, n, desc, expected):
        row = next(row for row in self.rows_at("out", p, n) if row[0] == desc)
        actual = list(map(int, row[2:]))
        assert actual == [v for pair in expected for v in pair], (p, n, desc, actual, expected)

    def delay(self, p, n, kind, desc, expected):
        row = next(row for row in self.rows_at(kind, p, n) if row[0] == desc)
        assert math.isclose(float(row[1]), expected, abs_tol=1e-6), (p, n, kind, row, expected)

    def field(self, p, n, name):
        return next(row[1:] for row in self.rows_at("field", p, n) if row[0] == name)

    def eq(self, p, n, name, expected):
        actual = self.field(p, n, name)
        if isinstance(expected, str):
            observed = actual[-1]
        elif isinstance(expected, (list, tuple)):
            observed = list(map(float, actual))
        else:
            observed = float(actual[0])
        assert observed == expected, (p, n, name, observed, expected)

    def array(self, p, n, name):
        return [row[1:] for row in self.rows_at("array", p, n) if row[0] == name]

    def levels(self, p, n, expected):
        assert self.array(p, n, "LevelNames") == [[v] for v in expected], (p, n, expected)

    def target(self, p, n, desc, expected):
        row = next(row for row in self.rows_at("var", p, n) if row[0] == desc)
        if expected is None:
            assert len(row) == 1, (p, n, row)
        else:
            assert len(row) == 2, (p, n, row)
            self.eq(p, int(row[1]), "ObjValue", expected)

    def actions(self, p, n):
        return [row[0] for row in self.rows_at("out", p, n)]

    def origin(self, p, n, origin, pos=None):
        self.eq(p, n, "Originator", origin)
        if pos is not None:
            self.eq(p, origin, "Location", pos)

    def require_class(self, p, n, cls):
        assert self.rows_at("node", p, n)[0][0] == cls, (p, n, cls)


P, C, T, TS, L, LS, I, IS = ("P", "Cin_221", "Tundra_01_NPC", "Tundra_01_S", "Slide_01_NPC",
                            "Slide_01_S", "Ice1_NPC_01", "Ice1_01_S")


def verify(g, case, witnesses, manifest):
    name = case["id"]
    key = name.split("-")[0]
    i, e = case["inputs"], case["expected"]
    out, eq = g.out, g.eq
    # Compare authored graphs, including connector input index and order, to
    # the lab's data. The behavioral alternatives use recorded live witnesses.
    if key == "O01":
        assert g.rows_at("chapter", P, i["id"]) == [[e["world"], e["record"]]]
        eq(P, e["event"], "PostLoadedChapter", i["id"])
        out(P, e["event"], "Out", e["links"])
        g.target(P, e["links"][0][0], "Destination", e["teleport_export"])
        eq(P, e["teleport_export"], "Location", e["position"])
        eq(P, e["teleport_export"], "Rotation", e["rotation"])
    elif key == "O02":
        out(P, 304, "Loaded and Visible", e["switch"])
        out(P, 305, "Loaded and Visible", e["audio"])
        assert witnesses["ordinary"] == [str(int(e["chapter_15_event"]))]
    elif key == "O03":
        out(P, 271, "Out", e["targets"])
        out(P, 266, "Out", e["switch_out"])
        assert e["empty_override_targets"]
        g.target(P, 266, "Target", None)
        eq(P, 266, "bSwitchToWonderland", 1)
        assert witnesses["archetype"] == [str(e["requested_archetype"])]
    elif key == "O04":
        g.levels(P, i["action"], e["level_names"])
        eq(P, i["action"], "bShouldBlockOnLoad", 1)
        out(P, i["action"], "Finished", e["finished"])
    elif key == "O05":
        flags = "".join(str(int(v)) for v in i["resolved_world_level_associated_and_integrated"])
        assert witnesses["wait_" + flags] == [str(int(e["can_enter_completion_tail"]))]
    elif key == "O06":
        out(P, 238, "Finished", e["siblings"])
        out(P, 253, "Out", e["gate_out"])
        out(P, 265, "Out", e["walking_out"])
        eq(P, 224, "EventName", e["remote"])
        assert not e["waits_for_audio_finished"]
        for n in (255, 256):
            out(P, n, "Finished", [])
    elif key == "O07":
        eq(C, 212, "EventName", i["remote"])
        out(C, 212, "Out", e["gate"])
        eq(C, 207, "bOpen", int(i["gate_open"]))
        out(C, 207, "Out", e["outputs"])
        eq(C, 12, "InterpLength", e["duration"])
        eq(C, 1, "Location", e["start_actor_position"])
        assert g.rows_at("camera", C, 208) == [[str(v) for v in e["start_camera_position"]]] or all(
            math.isclose(float(v), w, abs_tol=0.0001)
            for v, w in zip(g.rows_at("camera", C, 208)[0], e["start_camera_position"]))
    elif key == "O08":
        out(C, 208, "Completed", e["movie"])
        out(P, 319, "Out", e["persistent"])
        out(P, 284, "Out", e["after_toggle"])
        assert g.rows_at("level", P, 264) == [[e["unload"]]]
        out(P, 264, "Finished", e["after_unload"])
        out(P, 332, "221", e["ui"])
        out(C, 208, "Skipped", [])
    elif key == "O09":
        eq(P, 286, "Duration", e["ui_duration"])
        out(P, 286, "Out", e["ui_out"])
        g.delay(P, 287, "in", "Enable", e["upgrade_input_delay"])
        out(P, 287, "Out", e["upgrade_out"])
        out(P, 322, "Out", e["cp_start"])
        g.delay(P, 241, "in", "Save", e["save_input_delay"])
        g.target(P, 241, "Teleport Target", e["checkpoint"])
        eq(P, e["checkpoint"], "Location", e["restore_position"])
    elif key == "S01":
        order = [int(row[0]) for row in g.array(P, i["WorldInfo"], "StreamingLevels")]
        assert order == e["register"] and len(order) == e["count"]
        defined = {n for kind, p, n in g.rows if kind == "node" and p == P
                   and g.rows_at("node", p, n)[0][0] == "Engine.LevelStreamingKismet"}
        assert defined - set(order) == set(e["dormant"])
        for stream in manifest["streams"]:
            eq(P, stream["export"], "PackageName", stream["level"])
            assert [int(r[0]) for r in g.array(P, stream["export"], "EditorStreamingVolumes")] == stream["volumes"]
    elif key == "S02":
        registered = [int(row[0]) for row in g.array(P, 446, "StreamingLevels")]
        volumes = {str(v): [r for r in registered if any(int(row[0]) == v for row in
                   g.array(P, r, "EditorStreamingVolumes"))] for v in i["volumes"]}
        assert volumes == e["associations"]
        assert any(int(row[0]) == 0 for row in g.array(P, 113, "EditorStreamingVolumes"))
    elif key == "S03":
        point = 0 if name.endswith("playerstart") else 1
        *volumes, margin = g.rows_at("probe", P, point)[0]
        volumes = list(map(int, volumes))
        assert volumes == e["volumes"] and round(float(margin), 3) == e["min_plane_margin"]
        registered = [int(row[0]) for row in g.array(P, 446, "StreamingLevels")]
        assert [r for r in registered if any(int(row[0]) in volumes for row in
                g.array(P, r, "EditorStreamingVolumes"))] == e["registered_volume_requests"]
    elif key == "T01":
        g.origin(T, 3101, i["actor"], e["position"])
        out(T, 3101, "Touched", e["touched"])
        out(T, 3088, "Out", e["spawn"])
        for (n, pin), delay in zip(e["spawn"], e["per_input_delay"]):
            assert math.isclose(float(g.rows_at("in", T, n)[pin][1]), delay, abs_tol=1e-6)
        g.require_class(T, e["shield_factory"], "Engine.SeqAct_ActorFactory")
    elif key == "T02":
        eq(T, i["counter"], "ValueA", i["before"])
        out(T, i["dead"], "NPC Dead", [[3070, 0], [i["counter"], 0]])
        eq(T, i["counter"], "ValueB", e["after"])
        out(T, i["counter"], "A == B", e["next"])
    elif key == "T03":
        out(T, i["dead"], "NPC Dead", [[3070, 0]])
        eq(T, 3070, "ValueA", i["before_total"])
        assert e["total_after"] == i["before_total"] + 1 and e["minion_counter_after"] == 0
    elif key == "T04":
        out(T, i["dead"], "NPC Dead", [[i["counter"], 0]])
        eq(T, i["counter"], "ValueB", e["after"])
        out(T, i["counter"], "A == B", e["targets"])
        g.delay(T, 3042, "in", "In", e["delay"])
        out(T, 2649, "Tundra Doom DONE", e["parent"])
    elif key == "T05":
        out(P, 306, "Out", e["save"])
        g.target(P, 242, "Teleport Target", e["destination"])
        eq(P, e["destination"], "Location", e["position"])
        out(P, 242, "Finished", e["finished"])
        out(T, 3079, "Out", e["after_receipt"])
        g.delay(T, 2979, "in", "In", e["remote_delay"])
    elif key == "T06":
        for ev, origin, links in zip((2862, 2866), i["origins"], (e["touch1"], e["touch2"])):
            g.origin(TS, ev, origin)
            out(TS, ev, "Touched", links)
            assert all(not g.rows_at("node", TS, n)[0][0].endswith("SeqCond_Increment") for n, _ in links)
    elif key == "T07":
        eq(TS, 2857, "EventName", i["remote"])
        out(TS, 2857, "Out", e["tun"])
        out(TS, 2812, "Yeti", e["make_yeti_loop"])
        out(TS, 2812, "PopMushroom", e["pop"])
        g.target(TS, 2817, "Target", e["pad"])
        out(TS, 2812, "Completed", e["release"])
        out(P, 310, "Out", e["p"])
        out(P, 281, "Out", e["unload"])
    elif key in ("L01", "L02"):
        first = key == "L01"
        node = 2733 if first else 2734
        g.origin(L, node, i["actor"], e["position"])
        out(L, node, "Touched", e["touch"])
        out(L, 2694 if first else 2695, "Out", e["spawn" if first else "trigger"])
        if not first:
            for n in (2289, 2291):
                assert g.rows_at("in", L, n)[0][0] == "Trigger Fight Behavior"
    elif key == "L03":
        eq(L, i["counter"], "ValueB", e["after"])
        out(L, i["counter"], "A == B", e["reinforcement"])
        out(L, 2732, "Touched", e["touch_alternative"])
        out(L, 2631, "Out", e["first_gate_out"])
        eq(L, 2631, "AutoCloseCount", e["auto_close"])
        assert e["second_gate_out"] == []
    elif key == "L04":
        eq(L, i["counter"], "ValueB", e["after"])
        out(L, i["counter"], "A == B", e["targets"])
        out(L, 2600, "Finished", e["after_end_delay"])
        eq(L, 2600, "Duration", e["delay"])
        for n in range(2286, 2292):
            assert str(i["counter"]) in next(row[2::2] for row in g.rows_at("out", L, n) if row[0] == "NPC Dead")
    elif key == "L05":
        out(L, i["interp"], "Rubble", e["rubble"])
        out(L, i["interp"], "Completed", e["completed"])
        g.delay(L, 2609, "in", "In", e["finish_delay"])
        out(L, 2294, "CombatFinished", e["parent"])
        g.delay(L, 2522, "in", "In", e["remote_delay"])
        out(P, 309, "Out", e["p"])
        out(P, 283, "Out", e["p_unload"])
    elif key == "L06":
        marker = i["marker"] - 1
        g.origin(LS, 1300, i["touch_origin"])
        out(LS, [1296, 1297, 1298, 1295, 1294][marker], "A == B", e["equality"])
        g.target(LS, e["equality"][0][0], "Path Node", e["target"])
        eq(LS, e["target"], "Location", e["position"])
        eq(LS, e["equality"][0][0], "DeathType", e["death_type"])
    elif key == "L07":
        g.origin(LS, 1306, i["origin"])
        out(LS, 1306, "Touched", e["touch"])
        out(LS, 1306, "UnTouched", e["leave"])
        eq(LS, 1291, "CameraPreset", e["preset"])
        g.require_class(LS, 1291, "AliceGame.SeqAct_ToggleCameraPreset")
    elif key == "L08":
        g.origin(LS, 1299, i["destroyed"])
        out(LS, 1299, "Out", e["links"])
        assert not e["changes_fight_death_total"]
    elif key == "I01":
        g.origin(I, 1299, i["origin"], e["position"])
        out(I, 1299, "Touched", e["touch"])
        out(I, 1258, "Out", e["horse"])
        out(I, 1097, "Out", e["finish"])
        g.delay(I, 1178, "in", "In", e["finish_delay"])
    elif key == "I02":
        eq(IS, 659, "EventName", i["remote"])
        out(IS, 659, "Out", e["start"])
        eq(IS, 76, "InterpLength", e["duration"])
        out(IS, 638, "Completed", e["completion"])
        g.target(IS, 654, "Target", e["context"])
        eq(IS, e["context"], "Location", e["position"])
    elif key == "I03":
        g.origin(IS, 658, i["context_action_activated"])
        out(IS, 658, "Out", e["out"])
        out(IS, 632, "Out", e["after_gate"])
        out(IS, 633, "Out", e["first_pass"])
        out(IS, 655, "Out", e["hide_out"])
        eq(IS, 630, "AbilityToControl", e["type"])
        eq(IS, 633, "AutoCloseCount", 1)
    elif key == "I04":
        eq(IS, 64, "Movie", i["movie"])
        out(IS, 64, "Success", e["success"])
        eq(IS, 63, "MethodName", e["invoke"])
        assert g.rows_at("arg", IS, 63) == [e["arguments"]]
        out(IS, 66, "Out", e["on_close"])
        eq(IS, 65, "Movie", e["next_movie"])
    elif key == "I05":
        eq(IS, 67, "Movie", i["movie"])
        eq(IS, 67, "FSCommand", i["callback"])
        out(IS, 67, "Out", e["callback"])
        g.delay(IS, 67, "out", "Out", e["delay"])
        eq(IS, 627, "EventName", e["sends"])
        out(I, 1255, "Out", e["receiver"])
    elif key == "I06":
        assert g.rows_at("in", I, i["sequence"])[i["input"]][0] == "IceSnark Intro START"
        out(I, 1257, "Out", e["first"])
        g.delay(I, 993, "in", g.rows_at("in", I, 993)[5][0], e["delay"])
        g.require_class(I, e["factory"], "Engine.SeqAct_ActorFactory")
    elif key == "I07":
        out(I, i["dead"], "NPC Dead", e["delay_op"])
        eq(I, 1172, "Duration", e["delay"])
        out(I, 1172, "Finished", e["next"])
        for (n, pin), delay in zip(e["next"], e["input_delays"]):
            assert math.isclose(float(g.rows_at("in", I, n)[pin][1]), delay, abs_tol=1e-6)
            g.require_class(I, e["factory_by_prefab"][str(n)], "Engine.SeqAct_ActorFactory")
    elif key == "I08":
        eq(I, i["counter"], "ValueB", e["after"])
        out(I, i["counter"], "A == B", e["finish"])
        out(I, 995, "IceSnark Intro DONE", e["outgoing"])
        eq(I, 1100, "EventName", e["icicle_remote"])
    elif key == "I09":
        eq(IS, 660, "EventName", i["remote"])
        out(IS, 660, "Out", e["gate"])
        out(IS, 631, "Out", e["delayed"])
        out(IS, 637, "Completed", e["complete"])
        eq(IS, 657, "UIText", e["exit_tutorial"])
        out(P, 308, "Out", e["p"])
        out(P, 282, "Out", e["unload"])
        out(P, 260, "Finished", e["finish"])
        out(P, 323, "Out", e["save"])
        g.target(P, 243, "Teleport Target", e["checkpoint"])
    elif key == "I10":
        for desc, links in e.items():
            out(IS, i["interp"], desc, links)
    elif key == "B01":
        g.origin("Ice3_01_S", 983, i["origin"], e["position"])
        out("Ice3_01_S", 983, "Touched", e["touch"])
        out("Ice3_01_S", 972, "Completed", e["complete"])
    elif key == "B02":
        g.origin("Ice3_01_S", 982, i["origin"])
        out("Ice3_01_S", 982, "Touched", e["touch"])
        out("Ice3_01_S", 969, "Out", e["start"])
        out("Ice3_01_S", 971, "Completed", e["finish"])
        out("Ice3_01_S", 943, "TPCave", e["remote"])
        out(P, 317, "Out", e["p"])
        g.levels(P, 294, e["wait"])
    elif key == "B03":
        out(P, 314, "Out", e["quit"])
        out(P, 318, "Out", e["success"])
        out(P, 274, "Out", e["wait"])
        g.levels(P, 291, e["level_names"])
        out(P, 291, "Finished", e["after_wait"])
    elif key == "B04":
        g.origin(P, 325, i["checkpoint_actor"], e["location"])
        out(P, 325, "Touched", e["save"])
        out("Bottle1_01_S", 2248, "Touched", e["later_bottle1_touch"])
        eq("Bottle1_01_S", 2222, "EventName", e["sends"])
        out(P, 315, "Out", e["p"])
        g.target(P, 277, "Destination", e["destination"])
        out(P, 277, "Out", e["wait"])
        g.levels(P, 295, e["level_names"])
        out(P, 295, "Finished", e["complete"])
    elif key == "B05":
        g.origin(P, 324, i["checkpoint_actor"], e["location"])
        out(P, 324, "Touched", e["save"])
        out(P, 245, "Finished", e["save_done"])
        eq(P, 225, "EventName", e["sends"])
        out("Bottle2_NPC_01", 3822, "Out", e["bottle2_receiver"])
    elif key == "B05b":
        eq("Bottle2_01_S", 993, "EventName", i["remote"])
        out("Bottle2_01_S", 993, "Out", e["opens"])
        out("Ship_S", 2303, "Out", e["ship_cinematic_listener"])
        out(P, 307, "Out", e["ship_unload"])
        out(P, 280, "Out", e["unload_after_toggle"])
    elif key == "B06":
        g.origin("Cin_223", 206, i["origin"])
        out("Cin_223", 206, "Touched", e["touch"])
        out("Cin_223", 195, "Completed", e["matinee_complete"])
        out("Cin_223", 195, "Skipped", e["matinee_skipped"])
        eq("Cin_223", 196, "MovieName", e["bink"])
        out("Cin_223", 196, "Finished", e["finished"])
        out("Cin_223", 196, "Skipped", e["skipped"])
        eq("Cin_223", 190, "EventName", e["remote"])
    elif key == "B07":
        eq(P, 313, "EventName", i["remote"])
        out(P, 313, "Out", e["p"])
        g.target(P, 273, "Destination", e["dest"])
        out(P, 273, "Out", e["wait"])
        g.levels(P, 293, e["level_names"])
        out(P, 293, "Finished", e["finished"])
        out(P, 320, "Out", e["cp"])
        out(P, 240, "Finished", e["start"])
        eq(P, 226, "EventName", e["sends"])
    elif key == "B08":
        eq(P, 300, "PostLoadedChapter", i["chapter"])
        out(P, 300, "Out", e["out"])
        out(P, 278, "Out", e["next"])
        g.levels(P, 289, e["wait"])
        eq(P, int(g.field(P, 365, "ObjValue")[0]), "Location", e["bottle1_position"])
    elif key == "N01":
        assert witnesses["horse_" + str(i["WeaponLevel[1]"])] == [str(len(e["calls"]))]
    elif key == "N01b":
        expected = [e["health"], e["health_max"], int(e["sets_upgrade"]), int(e["notifies_ui"])]
        if i["already_upgraded"]:
            # Cooked OnUpgradeHealth's already-upgraded branch jumps to the
            # Health = HealthMax write at linked offset 198, not the return.
            assert witnesses["health_branch"] == ["198"]
            expected = [e["health_max"], e["health_max"], 0, 1]
            print(f"{name}: cooked branch refills and notifies without adding max health")
        assert witnesses["health_" + str(int(i["already_upgraded"]))] == list(map(str, expected))
    elif key == "N01c":
        g.target(TS, i["action"], "Target", i["target"])
        eq(TS, i["target"], "ZoneVelocity", e["later_launch_pre_gravity_velocity"])
        assert witnesses["mushroom"] == ["1", "0", "1", "0"]
    elif key == "N01d":
        g.target(IS, i["action"], "Target", i["target"])
        assert witnesses["context_enabled"] == ["1", "1", "0", "0"]
    elif key in ("N02", "N03"):
        p = i["package"]
        found = [n for kind, pkg, n in g.rows if kind == "node" and pkg == p
                 and g.rows_at("node", p, n)[0][0] == "Engine.StaticMeshComponent"
                 and g.field(p, n, "PhysMaterialOverride")[-1] == "PhysicalMaterials.Slide"]
        if key == "N02":
            assert found == e["components"]
            for n in found:
                eq(p, n, "PhysMaterialOverride", e["physical_material"])
            eq(p, e["physical_material"], "bSlide", int(e["bSlide"]))
        else:
            assert len(found) == e["explicit_slide_smc_overrides"]
    elif key == "N04":
        for p, n in e["pawn_exports"].items():
            g.require_class(p, n, "AliceGame.AliceGameIceSnarkPawn")
            eq(p, n, "Health", e["health"])
            eq(p, n, "HealthMax", e["health"])
            assert len(g.array(p, n, "NPCAnimationParaConfigs")) == e["anim_config_count"]
            assert len(g.array(p, n, "WeaponParas")) == e["weapons"]
            assert len({int(row[0]) for row in g.array(p, n, "EventPackages")}) == e["distinct_event_packages"]
    else:
        raise AssertionError(f"unverified lab case {name}")


def run(exe, lane, mode):
    with tempfile.TemporaryDirectory(prefix="amr-tundra-") as directory:
        result = subprocess.run([exe, lane, mode], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                env=dict(os.environ, AMR_CH2_TUNDRA_SAVE=directory))
    if result.returncode == 77:
        raise SystemExit(77)
    if result.returncode:
        print(result.stdout[-20000:], file=sys.stderr)
        raise SystemExit(result.returncode)
    assert "script error groups 0" in result.stdout and "gameplay package reopens 0" in result.stdout
    if mode == "nrm1":
        assert "native retention: " in result.stdout
    return result.stdout


def subset(output, prefix):
    return [row for row in output.splitlines() if row.startswith(prefix)]


def main():
    exe, lane, fixture, evidence = sys.argv[1:]
    if lane == "vectors":
        cases = json.loads(open(fixture, encoding="utf-8").read())["cases"]
        manifest = json.loads(open(evidence, encoding="utf-8").read())
        assert len(cases) == len({case["id"] for case in cases}) == 64
        traces = []
        for mode in ("retained", "nrm1"):
            graph = run(exe, "graph", mode)
            contracts = subset(run(exe, "contracts", mode), "witness contract ")
            witnesses = {row.split()[2]: row.split()[3:] for row in contracts}
            cooked = Graph(graph)
            for case in cases:
                try:
                    verify(cooked, case, witnesses, manifest)
                except (AssertionError, KeyError, StopIteration, IndexError) as exc:
                    raise AssertionError(f"{mode} {case['id']}: {exc}") from exc
            traces.append(subset(graph, "graph ") + contracts)
            print(f"{mode}: {len(cases)}/64 lab vectors")
    else:
        traces = [subset(run(exe, lane, mode), "witness route ") for mode in ("retained", "nrm1")]
        assert len(traces[0]) == 27
    assert traces[0] == traces[1], f"{lane} retained and NRM1 traces differ"
    print(f"{lane} SHA256 {hashlib.sha256(chr(10).join(traces[0]).encode()).hexdigest()}")


if __name__ == "__main__":
    main()
