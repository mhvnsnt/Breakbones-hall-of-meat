"""Verify the lab vectors against linked cooked data and live world witnesses."""
import hashlib
import json
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
from collections import defaultdict


def run(exe, lane, mode):
    with tempfile.TemporaryDirectory(prefix="amr-docks-") as save:
        result = subprocess.run([exe, lane, mode], env=dict(os.environ, AMR_CH2_SAVE=save),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode == 77:
        raise SystemExit(77)
    lines = result.stdout.splitlines()
    if result.returncode or "script error groups 0" not in lines or "gameplay package reopens 0" not in lines:
        print(result.stdout)
        raise AssertionError((lane, mode, result.returncode))
    return [" ".join(line.split()) for line in lines if line.startswith("witness ")] + [
        line for line in lines if line.startswith(("graph ", "stream f", "  f", "  matinee "))]
    # Only deterministic trace rows. Timing, I/O and disk-write completion are not compared.


class Graph:
    def __init__(self, rows):
        self.nodes, self.fields, self.out, self.variables = {}, {}, {}, {}
        self.rows = defaultdict(list)
        for line in rows:
            if not line.startswith("graph "):
                continue
            _, kind, package, export, *values = shlex.split(line)
            key = package, int(export)
            if kind == "node":
                self.nodes[key] = values
            elif kind == "field":
                self.fields[key + (values[0],)] = values[1:]
            elif kind == "out":
                self.out[key + (values[0],)] = [list(pair) for pair in zip(
                    map(int, values[2::2]), map(int, values[3::2]))]
            elif kind == "var":
                self.variables[key + (values[0],)] = list(map(int, values[1:]))
            else:
                self.rows[key + (kind,)].append(values)

    def pin(self, p, n, label, expected):
        got = self.out[p, n, label]
        assert got == expected, (p, n, label, got, expected)

    def field(self, p, n, label, expected):
        got = self.fields[p, n, label]
        want = expected if isinstance(expected, list) else [expected]
        assert len(got) == len(want), (p, n, label, got, expected)
        for a, b in zip(got, want):
            assert (float(a) == b if isinstance(b, (int, float)) else a == b), (p, n, label, got, expected)

    def row(self, p, n, label):
        return [v for row in self.rows[p, n, label] for v in row]

    def ref(self, p, n, connector):
        return [int(self.fields[p, v, "ObjValue"][0]) for v in self.variables[p, n, connector]]


P, I, J, D, T = "P", "Cin_211", "Cin_212", "Dock_01_S", "Cin_214"


def verify(g, witnesses, case):
    ident, x, e = case["id"], case["inputs"], case["expected"]
    key = ident.split("-")[0]
    pin, field, ref = g.pin, g.field, g.ref
    if key == "D01":
        assert g.row(P, x["chapter"], "chapter") == [e["world"], e["record"]]
        assert g.row(P, 14, "chapter") == ["AliceEntry", "REMOVED_DONTUSE_RedLight"]
        event = e["event_export"]
        field(P, event, "PostLoadedChapter", x["chapter"])
        pin(P, event, "Out", e["teleport_link"])
        assert ref(P, e["teleport_link"][0][0], "Destination") == [e["destination"]]
        field(P, e["destination"], "Location", e["location"])
        field(P, e["destination"], "Rotation", e["rotation"])
    elif key == "D02":
        pin(P, 127, "Loaded and Visible", e["london_lane"])
        pin(P, 128, "Loaded and Visible", e["audio_lane"])
        assert (g.nodes[P, 126][0] != g.nodes[P, 127][0]) == e["chapter_event_126_is_not_the_level_loaded_event"]
        assert witnesses.count("witness admission -1 0") == 1
    elif key == "D03":
        pin(P, x["teleport_emits_out"], "Out", e["ordered_targets"])
        pin(P, 119, "Out", [[e["wait_after_london_switch"], 0]])
        assert not g.variables[P, 119, "Target"] and g.variables[P, 120, "Target"] == [167]
        field(P, 105, "FadeTime", e["fade_time_s"])
        assert all(not g.out[P, 105, label] for label in ("Out", "Finished"))
    elif key == "D04":
        n = x["action"]
        assert g.row(P, n, "LevelNames") == e["level_names"]
        field(P, n, "bShouldBlockOnLoad", e["inherited_should_block"])
        field(P, n, "PawnPhysics", e["first_saved_pawn_physics"])
        pin(P, n, "Finished", e["next_links"])
    elif key == "D05":
        pin(P, x["checkpoint_action"], x["terminal"], e["first_target"])
        assert g.row(P, 112, "levels") == e["audio_levels"]
        field(P, 112, "bShouldBlockOnLoad", e["audio_is_blocking"])
        pin(P, 112, "Finished", e["next_after_audio"])
        assert e["set_physics"] == "PHYS_Walking"
        field(P, 118, "newPhysics", 1)
        pin(P, 118, "Out", e["walking_out"])
        field(P, 103, "EventName", e["broadcast"])
        assert ref(P, 107, "Teleport Target") == [85]
    elif key == "C01":
        field(I, 316, "EventName", x["received"])
        pin(I, 316, "Out", e["gate_links"])
        field(I, 306, "AutoCloseCount", e["gate_auto_close"])
        field(I, 306, "bOpen", 1)
        pin(I, 306, "Out", e["fanout"])
        field(I, g.variables[I, 310, "Data"][0], "InterpLength", e["authored_duration_s"])
        field(I, 310, "bIsSkippable", e["skippable"])
        field(I, 312, "bHidePlayer", e["hide_player"])
    elif key == "C02":
        pin(I, x["matinee"], x["terminal"], e["ordered_targets"])
        field(I, 305, "EventName", e["remote"])
        field(P, 131, "EventName", e["remote"])
        pin(P, 131, "Out", e["remote_to_latch"])
        field(P, g.variables[P, 117, "Value"][0], "bValue", e["latch_value"])
        assert g.fields[P, 132, "EventName"] != [e["remote"]]
    elif key == "C03":
        pin(I, x["level_event"], "Loaded and Visible", e["from_load"])
        pin(I, 313, "True", e["from_compare"])
        pin(I, 313, "False", e["false_links"])
        assert g.fields[I, g.variables[I, 313, "Bool"][0], "FindVarName"] == g.fields[P, 156, "VarName"]
        pin(I, 307, "Out", e["from_gate"])
        field(I, 309, "bLooping", e["loop"])
    elif key == "C04":
        pin(I, x["matinee"], "Out_of_Water", e["marker_links"])
        pin(I, 308, "Out", e["fallback_links"])
        field(I, 304, "EventName", e["audio_event"])
        field("Sound_01", 243, "EventName", e["audio_event"])
        # The music entry is on the terminal lane, not the marker/fallback.
        field("Music_01", e["music_receiver"], "EventName", g.fields[I, 305, "EventName"][0])
    elif key == "D06":
        field(P, x["event"], "Originator", x["originator"])
        pin(P, x["event"], "Touched", e["toggle_off"])
        assert ref(P, 122, "Target") == e["disabled_volumes"]
        pin(P, 122, "Out", e["unload_pin"])
        assert g.row(P, 115, "levels") == e["unload_names"]
    elif key in ("D07", "D08"):
        origin, event = x["originator"], x["event"]
        field(P, event, "Originator", origin)
        field(P, origin, "Location", e["location"])
        cylinder = int(g.fields[P, origin, "CollisionComponent"][0])
        field(P, cylinder, "CollisionRadius", e["radius"])
        field(P, cylinder, "CollisionHeight", e["half_height"])
        pin(P, event, "Touched", e["save"])
        save = e["save"][0][0]
        assert ref(P, save, "Teleport Target") == [e["respawn_target"]]
        pin(P, save, "Finished", e.get("after_finished", []))
        if "broadcast" in e:
            field(P, 104, "EventName", e["broadcast"])
    elif key == "C05":
        field(J, 363, "EventName", x["received"])
        pin(J, 363, "Out", e["ordered_targets"])
        field(J, 356, "EventName", e["first_broadcast"])
        field(J, 361, "bHidePlayer", e["hide_player"])
        field(J, g.variables[J, 359, "Data"][0], "InterpLength", e["authored_duration_s"])
    elif key == "C06":
        pin(J, x["matinee"], x["terminal"], e["ordered_targets"])
        pin(J, 358, "Out", e["destroy_out"])
        field(J, 357, "EventName", e["remote"])
        field(P, 132, "EventName", e["remote"])
        pin(P, 132, "Out", e["toggle_off"])
        actual = ref(P, 123, "Target")
        assert actual == e["disabled_volumes"], actual
        assert e["not_targeted_volume"] not in actual
        assert e["not_targeted_volume"] in map(int, g.row(P, 39, "EditorStreamingVolumes"))
        pin(P, 123, "Out", e["unload"])
    elif key == "D09":
        for n, label in zip(x["touch_events"], ("first", "second")):
            pin(D, n, "Touched", e[label])
        field(D, 356, "BlendTime", e["first_blend_s"])
        field(D, 357, "BlendTime", e["second_blend_s"])
        pin(D, 356, "MatineeBlendOut", e["first_outgoing_blend"])
        pin(D, 356, "MdatineeBlendIn", e["first_incoming_blend"])
    elif key == "T01":
        field(T, x["touch"], "Originator", x["originator"])
        pin(T, x["touch"], "Touched", e["start"])
        pin(T, 531, "Completed", e["completed"])
        field(T, 529, "EventName", e["remote"])
        field(P, 130, "EventName", e["remote"])
        pin(P, 130, "Out", e["save"])
        pin(P, 110, "Finished", e["after_save"])
        field(P, 111, "Duration", e["delay_s"])
        pin(P, 111, "Finished", e["after_delay"])
        index = int(g.fields[P, 106, "LoadChapterName"][0])
        assert g.row(P, index, "chapter") == [e["map"], e["chapter_record"]]
    elif key == "S01":
        active = list(map(int, g.row(P, x["world_info"], "StreamingLevels")))
        assert active == e["registered_stream_exports"]
        assert sorted(n for (p, n), (cls, _) in g.nodes.items()
                      if p == P and cls == "Engine.LevelStreamingKismet" and n not in active) == e["dormant"]
    elif key in {"S02", "S03", "S04", "S05", "S06"}:
        n = int(key[1:]) - 2
        assert list(map(int, g.row(P, n, "volumes"))) == e["volumes"]
        assert g.row(P, n, "coverage") == e["names"]
        assert [g.fields[P, i, "PackageName"][0] for i in e["registered_volume_requests"]] == e["names"]
        assert math.isclose(float(g.row(P, n, "margin")[0]), e["min_plane_margin_uu"], abs_tol=0.00006)
    elif key == "S07":
        n = int(e["point_inside_convex"])
        actual = float(g.row(P, x["originator"], "distance")[n])
        assert (actual <= 0.) == e["point_inside_convex"]
        assert math.isclose(actual, e["signed_max_plane_uu"], abs_tol=0.00006)
    elif key in {"W01", "W02", "W03", "W04"}:
        assert "witness row " + (e["first_fail"] or "ready") in witnesses
    elif key == "B01":
        assert f"witness admission {x['last_chapter'] if x['chapter_requested_latch'] else -1} {int(e['admission'])}" in witnesses
    elif key == "W05":
        actual = f"witness physics {x['captured_physics']} {e['queued_wait_physics']} {e['physics_on_ready']} {e['capture_reset']}"
        assert actual in witnesses
    elif key == "K01":
        assert "witness archetype 0 0 live-pawns 1" in witnesses
    elif key == "K02":
        assert "witness archetype 1 0 replaced-with-cooked-archetype 1" in witnesses
    else:
        raise AssertionError(f"unhandled lab vector {ident}")


def main(exe, lane, vector_path=None):
    if lane == "route":
        retained, nrm1 = (run(exe, "route", mode) for mode in ("retained", "nrm1"))
        assert retained == nrm1, "Docks route traces differ"
        assert sum(row.startswith("witness route ") for row in retained) == 12
        print("Docks route parity", hashlib.sha256("\n".join(retained).encode()).hexdigest())
        return
    cases = json.loads(Path(vector_path).read_text())["cases"]
    assert len({c["id"] for c in cases}) == len(cases) == 36
    traces = []
    for mode in ("retained", "nrm1"):
        rows = run(exe, "graph", mode)
        witnesses = run(exe, "contracts", mode)
        graph = Graph(rows)
        for case in cases:
            verify(graph, witnesses, case)
        traces.append([row for row in rows if row.startswith("graph ")] +
                      [row for row in witnesses if row.startswith("witness ")])
        print(f"{mode}: 36/36")
    assert traces[0] == traces[1], "Docks graph/contract traces differ"
    print("Docks vector parity", hashlib.sha256("\n".join(traces[0]).encode()).hexdigest())


if __name__ == "__main__":
    main(*sys.argv[1:])
