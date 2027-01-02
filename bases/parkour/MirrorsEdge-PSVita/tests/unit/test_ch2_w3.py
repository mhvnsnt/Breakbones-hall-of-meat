"""Qualify the private cooked Coral-to-Ride graph and its live progression."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from test_ch2_tundra import Graph

P = "Chapter2_W3_P"
RIDE = "Chapter3_L1_P"
BOARD = "AliceGame"
HUB = "Chapter2_W3_Kelp_Hub_S"
TANK = "Chapter2_W3_Ship_07_NPC"


def verify(g, case, witnesses):
    name = case["id"]
    i, e = case["inputs"], case["expected"]
    p = i.get("package")
    for row in e.get("outputs", []):
        g.out(p, row["export"], row["pin"], row["targets"])
        g.delay(p, row["export"], "out", row["pin"], row["delay"])
    for row in e.get("properties", []):
        g.eq(p, row["export"], row["property"], row["value"])

    if "trigger_export" in i:
        g.eq(p, i["trigger_export"], "Originator", i["trigger_actor"])
    if "config" in e:
        for index in i["chapters"]:
            assert g.rows_at("chapter", P, index) == [e["config"][str(index)]]
    elif "rows" in e:
        if "world_info" in i:
            rows = g.array(p, i["world_info"], "StreamingLevels")
            assert rows == [[str(r["export"]), r["package"], r["kind"]] for r in e["rows"]]
        else:
            for n, rows in e["rows"].items():
                assert g.rows_at("level", p, int(n)) == [[level] for level in rows]
    elif "allowed" in e:
        assert g.rows_at("node", BOARD, i["script_export"])[0][1].endswith(".CanMove")
        row = witnesses["can-move", f"{i['selected']}/{i['empty']}"]
        assert row == [str(int(e["allowed"]))], row
    elif "used_after_move" in e:
        assert g.rows_at("node", BOARD, i["script_export"])[0][1].endswith(".PostMove")
        assert g.rows_at("node", BOARD, i["grid_check_export"])[0][1].endswith(".CheckPuzzleComplete")
        row = witnesses["budget", f"{i['used_before_move']}/{int(i['layout_matches'])}"]
        assert row == [str(e["used_after_move"]), str(e["remaining_ui"]), e["result"],
                       str(int(e["check_solution"]))], row
    elif "entry_destination" in e:
        row = witnesses["crypt", str(i["before"])]
        assert row == [str(e["after"]), e["pin"], str(e["entry_destination"]),
                       *map(str, e["completion_destination"])], row
        assert e["after"] == i["before"] + i["step"] and i["b"] == 1
    elif "seconds" in e:
        g.eq("Engine", e["cdo_export"], "Duration", e["seconds"])
        g.eq(p, i["delay_action"], "Duration", e["seconds"])
    elif "archetype" in e:
        factory = int(g.field(p, i["factory_action"], "Factory")[0])
        assert e["archetype"] in g.field(p, factory, "ArchetypePawn")
        assert g.rows_at("node", TANK, 108)[0][0].endswith("." + e["pawn_class"])
    elif "ordered" in e:
        g.eq(p, i["package_export"], "EventPackageNameTag", "SwitchToStage2")
        actions = g.array(p, i["package_export"], "ScriptEvents")
        assert len(actions) == 43
        for row in e["ordered"]:
            n = row["export"]
            assert actions[row["index"]] == [str(n)]
            assert g.rows_at("node", p, n)[0][0].endswith("." + row["class"])
        g.eq(p, 4390, "ActiveEventName", e["event"])
        g.eq(p, 4635, "HP", e["actor6_enable_hp"])
    else:
        assert "outputs" in e and "properties" in e, name

    # Timing on sender inputs is separate from the output delays in the vectors.
    extra_delays = {
        "Coral_01_NPC-finish": (3713, 3.0),
        "Coral_02_NPC-finish": (2946, 3.0),
        "Coral_03_NPC-finish": (2492, 3.0),
        "tank-flee-not-death-gate": (3167, 1.0),
    }
    if name in extra_delays:
        n, delay = extra_delays[name]
        if n is not None:
            g.delay(p, n, "in", "In", delay)
    if name == "tank-flee-not-death-gate":
        g.delay(p, 3129, "in", "In", 1.0)


def run(binary, lane, mode, env):
    result = subprocess.run([binary, lane, mode], env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    if result.returncode == 77:
        raise SystemExit(77)
    if result.returncode:
        print(result.stdout[-24000:], flush=True)
        raise RuntimeError(f"{mode} {lane} failed ({result.returncode})")
    assert "gameplay package reopens 0" in result.stdout and "script error groups 0" in result.stdout
    return result.stdout


def main():
    binary, vectors = sys.argv[1:3]
    suite = json.loads(Path(vectors).read_text(encoding="utf-8"))
    assert suite["id"] == "LAB-CH2-W3-CORAL-TO-RIDE"
    cases = suite["cases"]
    assert len(cases) == len({case["id"] for case in cases}) == 87
    assert sum(len(row["targets"]) for case in cases
               for row in case["expected"].get("outputs", [])) == 348
    parity = []
    for mode in ("retained", "nrm1"):
        with tempfile.TemporaryDirectory() as saves:
            env = dict(os.environ, AMR_CH2_W3_SAVE=saves)
            graph = run(binary, "graph", mode, env) + run(binary, "ride-graph", mode, env)
            route = run(binary, "route", mode, env)
            board = run(binary, "board-contracts", mode, env)
        # Different physical package admission order does not change an
        # individual authored array, which is checked in its original order.
        rows = sorted(line for line in graph.splitlines() if line.startswith("graph "))
        rows += [line for line in (route + board).splitlines() if line.startswith("witness ")]
        parity.append("\n".join(rows).encode())
        witnesses = {tuple(row[1:3]): row[3:] for line in rows if line.startswith("witness ")
                     for row in [shlex.split(line)]}
        g = Graph(graph)
        assert len({p for kind, p, _ in g.rows if kind == "node" and p != "Engine"}) == 27
        for case in cases:
            try:
                verify(g, case, witnesses)
            except Exception as error:
                raise AssertionError(f"{mode} {case['id']}: {error}") from error
            print(f"{mode} {case['id']}", flush=True)
        for line in route.splitlines():
            if line.startswith("witness "):
                print(f"{mode} {line}")
        print(f"{mode} {len(cases)}/{len(cases)} lab cases checked, 348 edges across 27 cooked packages, "
              "live Chapter_22 to Chapter_27, script error groups 0, gameplay package reopens 0", flush=True)
    assert parity[0] == parity[1], "emitted cooked graph and runtime witnesses differ"
    print("Coral-to-Ride graph and runtime parity SHA-256", hashlib.sha256(parity[0]).hexdigest(), flush=True)


if __name__ == "__main__":
    main()
