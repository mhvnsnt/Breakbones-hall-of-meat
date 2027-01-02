"""Compare the authored W1 completion vectors with live cooked fixtures."""
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_ch2_tundra import Graph

P, ICE, CAVE, B1, B2, N, SH, SS, C, R, W, A = (
    "P", "Ice1_NPC_01", "Ice3_01_S", "Bottle1_01_S", "Bottle2_01_S",
    "Bottle2_NPC_01", "Ship_NPC", "Ship_S", "Cin_223", "Ride_01_S",
    "Chapter2_W2_P", "AliceGame")

# Map fields in the lab vectors to the cooked export owning the output.
ROUTE_EDGES = {
    "R01": [(CAVE, 979, "receiver"), (CAVE, 980, "close"), (CAVE, 974, "set_mesh"), (CAVE, 964, "collision")],
    "R02": [(B1, 2242, "event"), (B1, 2244, "factory"), (B1, 2223, "finish"), (B1, 2229, "after_delay")],
    "R03": [(B1, 2243, "activation"), (B1, 2235, "finish"), (B1, 2248, "teleport_link")],
    "R04": [(P, 315, "fade"), (P, 235, "fade_finished"), (P, 277, "after_teleport"),
            (P, 295, "fade_back"), (P, 234, "cinematic_off")],
    "R05": [(N, 3822, "receiver"), (N, 3825, "spawn")],
    "R06": [(N, 3867, "receiver"), (N, 3826, "ops")],
    "R07": [(N, 3810, "reinforcement"), (N, 3827, "factory")],
    "R08": [(N, 3811, "finish"), (N, 3250, "send")],
    "R09": [(B2, 993, "receiver"), (B2, 985, "rubble"), (B2, 985, "finished"),
            (P, 311, "p_off"), (P, 279, "p_unload"), (P, 258, "finish"), (P, 330, "save_input"), (P, 321, "save")],
    "R10": [(B2, 1001, "path_variable_swap")],
    "R11": [(SH, 996, "a"), (SH, 997, "b"), (SH, 971, "spawn_a"), (SH, 970, "spawn_b")],
    "R12": [(SH, 954, "second_out"), (P, 307, "off"), (P, 280, "unload")],
    "R13": [(SS, 2313, "trigger"), (SS, 2284, "changes_duration_out"), (SS, 2304, "reset"), (SS, 2283, "reset_out")],
    "R14": [(C, 195, "finished"), (C, 195, "matinee_skip"), (C, 196, "bink_finish"),
            (C, 196, "bink_skip"), (P, 273, "after_teleport"), (P, 240, "checkpoint_out")],
    "R15": [(R, 2124, "receive"), (R, 1993, "intro"), (R, 2010, "ui")],
    "R16": [(R, 448, "out"), (R, 1999, "rail_start")],
    "R17": [(R, 444, "open_success"), (R, 2129, "update_remote"), (R, 446, "p1"),
            (R, 447, "p2"), (R, 445, "p3")],
    "R18": [(R, 2126, "out"), (R, 2071, "next"), (R, 2067, "write_out"), (R, 2040, "sound_out")],
    "R20": [(R, 2111, "gate"), (R, 1995, "on_pass"), (R, 2087, "hide_out"),
            (R, 1922, "after_factory"), (R, 2125, "death_remote")],
    "R22": [(R, 1997, "score"), (R, 1925, "updates")],
    "R23": [(R, 2011, "out"), (R, 1994, "gate")],
    "R24": [(R, 2012, "sends"), (P, 316, "save"), (P, 247, "finish"), (P, 248, "next")],
    "R25": [(W, 517, "out"), (W, 487, "switch"), (W, 483, "dress"), (W, 440, "dress_out"),
            (W, 503, "finish"), (W, 444, "save_out"), (W, 480, "walking_out")],
}


def verify(g, case, witnesses, route):
    case_id = case["id"]
    key = case_id.split("-")[0]
    i, e = case["inputs"], case["expected"]

    def edge(p, n, pairs, desc=None):
        actual = [[int(v) for v in row[2:]] for row in g.rows_at("out", p, n)
                  if desc is None or row[0] == desc]
        assert [v for pair in pairs for v in pair] in actual, (p, n, desc, pairs, actual)

    def var(p, n, desc):
        return int(next(row[1] for row in g.rows_at("var", p, n) if row[0] == desc))

    eq = g.eq
    for package, export, field in ROUTE_EDGES.get(key, ()):
        edge(package, export, e[field])
    if key == "R01":
        eq(CAVE, 979, "EventName", i["remote"])
        g.target(CAVE, 964, "Target", e["door_actor"])
        g.target(CAVE, 963, "Target", e["disabled_trigger"])
    elif key == "R02":
        eq(B1, 2242, "Originator", i["destroyed"])
        eq(B1, 2243, "Originator", e["separate_from_snout"])
    elif key == "R03":
        eq(B1, 2243, "Originator", i["destroyed"])
        eq(B1, 2248, "Originator", e["teleport_touch"])
    elif key == "R04":
        g.target(P, 277, "Destination", e["destination"])
        g.levels(P, 295, e["waits"])
    elif key == "R05":
        eq(N, 3822, "EventName", i["remote"])
        assert not e["shield"] and "only two wandering Snarks" in route
    elif key == "R06":
        g.origin(N, 3867, i["touch"], e["position"])
        eq(N, 3665, "EventName", e["music"])
    elif key == "R07":
        assert "Mini admitted at two deaths" in route and e["after"] == i["before"] + 1
    elif key == "R08":
        eq(N, 3666, "EventName", e["remote"])
        g.delay(N, 3666, "in", "In", e["delay"])
        assert "fourth Bottle2 death scheduled delayed" in route
    elif key == "R09":
        g.target(B2, 984, "Target", e["collision_actor"])
        g.target(P, 239, "Teleport Target", e["checkpoint"])
    elif key == "R10":
        eq(B2, 1001, "Originator", i["touch"])
        g.target(B2, 990, "Value", e["replacement_anchor"])
    elif key == "R11":
        for n, origin in zip((996, 997), i["origins"]):
            eq(SH, n, "Originator", origin)
        for name, pair in zip(e["inputs"], e["spawn_a"] + e["spawn_b"]):
            assert g.rows_at("in", SH, pair[0])[pair[1]][0] == f"Spawn NPC ({name})"
    elif key == "R12":
        assert g.array(SH, 954, "Indices") == [[str(e["first"])]]
        eq(SH, 954, "IncrementAmount", e["second"] - e["first"])
        assert "first completion kept Ship loaded" in route and "second completion unloaded Ship NPC" in route
    elif key == "R13":
        eq(SS, 2313, "Originator", i["touch"])
    elif key == "R14":
        edge(C, 196, e["bink_finish"], "Finished")
        edge(C, 196, e["bink_skip"], "Skipped")
        eq(C, 196, "MovieName", e["movie"])
        g.levels(P, 293, e["waits"])
    elif key == "R15":
        eq(R, 461, "InterpLength", e["intro_length"])
        eq(R, 443, "Movie", e["movie"])
        eq(R, 448, "FSCommand", e["on_close"])
    elif key == "R16":
        g.target(R, 2101, "Target", e["rail_actor"])
        eq(R, 2011, "PlayRate", e["rate"])
        eq(R, 463, "InterpLength", e["interp_length"])
        assert "rail and controller mirror" in route
    elif key == "R17":
        for n, variable in zip((446, 447, 445), e["order"]):
            eq(R, n, "Variable", variable)
        eq(R, 442, "MethodName", e["order"][-1])
        initial = {g.field(R, n, "VarName")[-1]: int(g.field(R, n, "IntValue")[0])
                   for kind, p, n in g.rows if kind == "node" and p == R and
                   g.rows_at("node", R, n)[0][0] == "Engine.SeqVar_Int"}
        assert [initial[n] for n in ("currentHP", "maxHP", "Score")] == [e["hp"], e["max_hp"], e["score"]]
    elif key in ("R18", "R19"):
        delta = int(g.field(R, var(R, 2071, "B"), "IntValue")[0])
        hp = i["before_hp"] - delta
        assert hp == e.get("hp", e.get("after_hp"))
        if key == "R19":
            n, condition = {2069: (2110, "A == B"), 2068: (2112, "A == B"), 1995: (2111, "A <= B")}[e["effect"]]
            edge(R, n, [[e["effect"], 0]], condition)
            threshold = int(g.field(R, var(R, n, "B"), "IntValue")[0])
            assert hp == threshold if condition == "A == B" else hp <= threshold
    elif key == "R22":
        eq(R, var(R, 1925, "A"), "IntValue", e["delta"])
        eq(R, var(R, 1925, "IntResult"), "FindVarName", "Score")
    elif key == "R21":
        for name, pairs in e["keys"].items():
            edge(R, i["matinee"], pairs, name)
    elif key == "R24":
        eq(P, 248, "Duration", e["delay"])
        eq(P, 236, "LoadChapterName", e["chapter"])
        assert "native LoadChapter(18)" in route
    elif key == "R25":
        g.target(W, 487, "Destination", e["dest"])
        eq(W, e["dest"], "Location", e["location"])
        eq(W, 440, "AliceDress", "AWD_WaterDress")
        g.levels(W, 503, e["waits"])
        assert f"native LoadChapter({i['chapter']}) requested {e['map']} / {e['key']}" in route
    elif key == "R26":
        for p, values in e["overrides"].items():
            material = values["material_export"]
            eq(p, material, "bSlide", 1)
            actual = sorted(n for kind, pkg, n in g.rows if kind == "field" and pkg == p and
                            any(r[:2] == ["PhysMaterialOverride", str(material)]
                                for r in g.rows_at("field", p, n)))
            assert actual == values["components"], (p, actual)
    elif key == "I01":
        actual = []
        for row in g.rows_at("notify", ICE, i["anim_export"]):
            if not row[2].endswith("ToggleMeleeAttackCollision"):
                continue
            n, t, _, _, name, active, raw, delay, count, kb, _, strength, npc, on_hit, _ = row
            actual.append(dict(notify=int(n), time=float(t), active=bool(int(active)), raw_damage=float(raw),
                               class_name=name, retrigger=float(delay), max_hits=int(count),
                               knockback=int(kb), strength=None if strength == "EDSTR_Weak" else strength,
                               damage_for_npcs=int(npc), activate_on_hit=bool(int(on_hit))))
        assert actual == e["notifications"]
    elif key == "I02":
        raw, hp, frozen_count, remaining, time, cls, projectile, *assets = witnesses["breath", "0"]
        assert (int(raw), int(hp), int(remaining)) == (e["packet_damage"], e["health"], e["track_remaining"])
        assert bool(int(frozen_count)) == e["freeze_hit_consumed"] and float(time) == e["cooldown"]
        assert cls.split(".")[-1] == e["take_damage_class"] and bool(int(projectile)) == e["projectile"]
        assert assets == e["physics_assets"]
    elif key == "I03":
        remaining = i["remaining"]
        for n, admitted in enumerate(e["admitted"]):
            left, hp = map(int, witnesses["repeat", str(n)])
            remaining -= int(admitted)
            assert left == remaining and (hp < 35) == e["decreases_hp"][n]
    elif key == "I04":
        n = ("initial", "too-soon", "within-limit", "at-limit", "stale", "already-frozen").index(
            case_id.removeprefix("I04-freeze-"))
        time, count, frozen = witnesses["freezing", str(n)]
        assert float(time) == e["set_timestamp"] and int(count) == e["count"]
        assert bool(int(frozen)) == (e["call_start_frozen"] or i["already_frozen"])
    elif key == "I05":
        assert witnesses["freeze-ended", "1"] == []
    elif key in ("I06", "I07"):
        actual = []
        for n, row in enumerate(g.array(ICE, i["package"], "ScriptEvents")):
            target = int(row[0])
            typ = g.rows_at("node", ICE, target)[0][0].split(".")[-1]
            actual.append([n, typ.removeprefix("SphinxSequence"), target])
        assert actual == e["actions"]
        nodes = {typ: n for _, typ, n in actual}
        eq(ICE, nodes["EventPlayAnim"], "AnimNameIndex", e["anim_slot"])
        eq(ICE, nodes["EventChangeFightConditionIndex"], "ConditionIndex", e["fight_condition"])
        eq(ICE, nodes["EventChangeAnimTreeBlendingBranch"], "BranchIndex", e["branch"])
        if "wait" in e:
            eq(ICE, nodes["EventWaitTime"], "WaitTime", e["wait"])
    elif key == "I09":
        assert [int(r[0]) for r in g.array(ICE, 1826, "RandomJumpIndexList")] == e["nodes"]
        assert [g.field(ICE, (0, 1842, 1841, 1840)[n], "PackageName")[-1] for n in e["nodes"]] == e["selected"]
    elif key == "I08":
        for sample, value in zip(i["branch_samples"], e["stored_values"]):
            assert witnesses["anim-branch", str(sample)] == [str(value), str(int(e["advances_cursor"]))]
    elif key == "I10":
        for n, actual in enumerate(g.rows_at("variant", ICE, i["fight_agent"])):
            variant = e["variants"][n]
            assert actual == [str(n), variant["name"], str(int(variant["near_delay"])), str(int(variant["far_delay"]))]
            rows = [r[1:] for r in g.rows_at("subcondition", ICE, i["fight_agent"]) if int(r[0]) == n]
            assert len(rows) == len(variant["rows"])
            for row, expected in zip(rows, variant["rows"]):
                _, kind, chance, distance, name, _, weapon, event, active, cap = row
                assert dict(condition=kind, chance=float(chance), distance=float(distance), name=name,
                            weapon=weapon, misc_event_index=int(event), active=bool(int(active)),
                            max_triggers=int(cap)) == expected
        assert len(g.rows_at("variant", ICE, i["fight_agent"])) == len(e["variants"])
        eq(ICE, 1766, "CollisionType", e["burrow_in_collision"])
        eq(ICE, 1764, "CollisionType", e["burrow_out_collision"])
    elif key == "H01":
        rows = g.rows_at("horselevel", A, i["weapon_archetype"])
        row = next(r for r in rows if int(r[0]) == i["level"])
        assert list(map(int, row[1:])) == [e["running_no_lock"], e["switch"]]
        actual = [r[1:] for r in g.rows_at("combo", A, i["weapon_archetype"]) if int(r[0]) == i["level"]]
        expected = [[str(int(v)) if isinstance(v, bool) else str(v) for v in x.values()] for x in e["rows"]]
        assert len(actual) == len(expected)
        for a, b in zip(actual, expected):
            assert a[:3] == b[:3] and list(map(float, a[3:7])) == list(map(float, b[3:7])) and a[7:] == b[7:]
    elif key in ("H02", "H03"):
        rows = g.rows_at("notify", A, i.get("sequence", i.get("clip")))
        if key == "H02":
            actual = []
            for n, time, cls, *fields in rows:
                cls = cls.split(".")[-1]
                if "Combo" in cls or cls.endswith("ToggleMeleeAttackCollision"):
                    actual.append(dict(id=int(n), clip_time=float(time), kind=cls,
                                       active=cls.endswith("ToggleMeleeAttackCollision") and fields[2] == "1",
                                       affects_dodge=fields[-1] == "1"))
            assert actual == e["ordered_by_clip_time"]
        else:
            active = next(r for r in rows if r[2].endswith("ToggleMeleeAttackCollision") and r[5] == "1")
            assert float(active[1]) == e["clip_time"] and active[11] == e["strength"]
            assert math.isclose(float(active[1]) / i["rate"], e["elapsed_s"], abs_tol=1e-10)
    elif key == "H05":
        row, residual, off = witnesses["wall", str(i["damage"])]
        assert (int(row), float(residual), bool(int(off))) == (e["row"], e["residual"], e["collision_off"])
        assert bool(int(off)) == e["final_break"]
    elif key == "H06":
        filters = [g.array(B1, 231, "DamageTypes"), g.array(SS, 247, "DamageTypes")]
        assert [not rows or any(r[-1].endswith("." + i["class"]) for r in rows)
                for rows in filters] == e["admitted_type"]
    elif key == "H04":
        sample = {1.0: 0, 1.2: 1, 1.4: 2}[i["alice_multiplier"]]
        assert witnesses["horse-damage", str(sample)] == [str(e["damage"])]
    elif key == "H07":
        actual = []
        for n in range(3):
            typed, null = map(int, witnesses["horse-getter", str(n)])
            assert typed != null
            actual.append("horse" if typed else None)
        assert actual == e["returns"]
    elif key == "N01":
        sample = 3 if i["on"] and i["off"] else 0 if i["on"] else 1 if i["off"] else 2
        assert witnesses["rail", str(sample)] == [str(int(e["enabled"])),
                                                   str(int(e["mirror_to_compatible_controller"]))]
    elif key == "N02":
        write = e["state_writes"][0]
        assert witnesses["turret", str(write["target"])] == [
            str(int(write["shoot_latch"])), str(int(write["keep_firing"])),
            str(int(e["immediate_projectile_spawn"]))]
    return key in ROUTE_EDGES or key in {"R19", "R21", "R26", "I01", "I02", "I03", "I04", "I05", "I06", "I07",
                                        "I08", "I09", "I10", "H01", "H02", "H03", "H04", "H05", "H06", "H07",
                                        "N01", "N02"}


def run(binary, lane, mode, env):
    result = subprocess.run([binary, lane, mode], env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    if result.returncode == 77:
        raise SystemExit(77)
    if result.returncode:
        print(result.stdout[-18000:])
        raise RuntimeError(f"{mode} {lane} failed")
    assert "gameplay package reopens 0" in result.stdout and "script error groups 0" in result.stdout
    return result.stdout


def main():
    binary, vectors = sys.argv[1:3]
    cases = json.loads(Path(vectors).read_text(encoding="utf-8"))["cases"]
    assert len(cases) == 73
    parity = []
    for mode in ("retained", "nrm1"):
        with tempfile.TemporaryDirectory() as saves:
            env = dict(os.environ, AMR_CH2_TUNDRA_SAVE=saves)
            route = run(binary, "completion", mode, env)
            graph = run(binary, "completion-graph", mode, env) + run(binary, "crash-graph", mode, env)
        rows = [line for line in (graph + route).splitlines()
                if line.startswith(("graph ", "witness "))]
        parity.append("\n".join(rows).encode())
        witnesses = {tuple(line.split()[1:3]): line.split()[3:] for line in rows if line.startswith("witness ")}
        g = Graph(graph)
        coverage = []
        for case in cases:
            try:
                if verify(g, case, witnesses, route):
                    coverage.append(case["id"])
                    print(f"{mode} {case['id']}", flush=True)
            except Exception as error:
                raise AssertionError(f"{mode} {case['id']}: {error}") from error
        print(f"{mode} {len(coverage)}/{len(cases)} lab cases checked, route reached Chapter_18", flush=True)
        assert len(coverage) == len(cases)
    assert parity[0] == parity[1], "emitted cooked graph and runtime witnesses differ"
    print("completion graph and route parity SHA-256", hashlib.sha256(parity[0]).hexdigest())


if __name__ == "__main__":
    main()
