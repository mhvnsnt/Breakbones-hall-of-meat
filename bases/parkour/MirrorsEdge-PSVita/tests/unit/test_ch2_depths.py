"""Qualify the two Deluded Depths vector sets against reflected cooked data."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_ch2_tundra import Graph


TOWN1 = "Chapter2_W2_Town_01_NPC"
TOWN4 = "Chapter2_W2_Town_04_NPC"


def one(g, kind, package, export):
    row, = g.rows_at(kind, package, export)
    return row


def detail(g, package, export, key):
    row, = [values for label, *values in g.rows_at("detail", package, export) if label == key]
    return row


def notify_time(g, package, clip, notify):
    size, = detail(g, package, clip, "Notifies.size")
    rows = [j for j in range(int(size)) if int(detail(g, package, clip, f"Notifies[{j}].Notify")[0]) == notify]
    j, = rows
    return float(detail(g, package, clip, f"Notifies[{j}].Time")[0])


def verify(g, case):
    i, e = case["inputs"], case["expected"]
    p = i.get("package")
    if set(e) == {"config"}:
        assert set(map(int, e["config"])) == set(i["chapters"])
        for n, value in e["config"].items():
            assert one(g, "chapter", "config", int(n)) == value
    elif set(e) == {"outputs", "properties"}:
        for output in e["outputs"]:
            n, pin = output["export"], output["pin"]
            g.out(p, n, pin, output["targets"])
            g.delay(p, n, "out", pin, output["delay"])
        for field in e["properties"]:
            g.eq(p, field["export"], field["property"], field["value"])
    elif set(e) == {"position"}:
        g.eq(p, i["export"], "Location", e["position"])
    elif set(e) == {"rows"}:
        if isinstance(e["rows"], dict):
            for n, rows in e["rows"].items():
                g.levels(p, int(n), rows)
        else:
            order = [int(x[0]) for x in g.array(p, i["world_info"], "StreamingLevels")]
            assert order == [row["export"] for row in e["rows"]]
            for row in e["rows"]:
                g.require_class(p, row["export"], "Engine." + row["kind"])
                g.eq(p, row["export"], "PackageName", row["package"])
    elif set(e) == {"archetype", "pawn_class"}:
        actual = one(g, "factory", p, i["factory_action"])
        assert actual == [e["archetype"], "AliceGame." + e["pawn_class"]], actual
    elif set(e) == {"clip_time", "settings", "exact_inventory_class", "pawn_hp"}:
        notify = i["notify"]
        assert notify_time(g, p, i["clip"], notify) == e["clip_time"]
        archetype = {TOWN4: 91, TOWN1: 164}[p]
        for field, hp in zip(("Health", "HealthMax"), e["pawn_hp"]):
            g.eq(p, archetype, field, hp)
        for field, value in e["settings"].items():
            if field == "WeaponClass":
                assert one(g, "ref", p, notify) == [str(value), e["exact_inventory_class"]]
            else:
                g.eq(p, notify, field, value)
        size, = detail(g, p, archetype, "WeaponParas.size")
        weapon_rows = {detail(g, p, archetype, f"WeaponParas[{j}].WeaponClass")[-1]: j
                       for j in range(int(size))}
        assert e["exact_inventory_class"] in weapon_rows
    elif set(e) == {"projectile_class", "projectile_cdo", "fields"}:
        weapon = i["weapon_cdo"]
        cls = "AliceGame." + e["projectile_class"]
        assert detail(g, "AliceGame", weapon, "WeaponProjectiles[0]")[-1] == cls
        cdo = e["projectile_cdo"]
        g.require_class("AliceGame", cdo, cls)
        assert i["npc_row_projectile_archetype"] is None
        package, archetype, slot = {15040: (TOWN4, 91, 1), 15094: (TOWN1, 164, 1),
                                    15096: (TOWN1, 164, 2)}[weapon]
        assert detail(g, package, archetype, f"WeaponParas[{slot}].ProjectileArchetype") == ["0"]
        for field, value in e["fields"].items():
            g.eq("AliceGame", cdo, field, value)
    elif set(e) == {"authored_order"}:
        archetype = i["pawn_archetype"]
        size, = detail(g, p, archetype, "WeaponParas.size")
        observed = []
        for j in range(int(size)):
            key = f"WeaponParas[{j}].RangeAttackSocketArray"
            count, = detail(g, p, archetype, key + ".size")
            observed.append([detail(g, p, archetype, f"{key}[{k}]")[0] for k in range(int(count))])
        assert observed == e["authored_order"], observed
    elif set(e) == {"enable", "disable", "damage", "notifies"}:
        enable, disable = e["notifies"]
        assert notify_time(g, p, i["clip"], enable) == e["enable"]
        assert notify_time(g, p, i["clip"], disable) == e["disable"]
        assert one(g, "ref", p, enable) == one(g, "ref", p, disable)
        g.require_class(p, enable, "AliceGame.AliceAnimNotify_ToggleMeleeAttackCollision")
        g.require_class(p, disable, "AliceGame.AliceAnimNotify_ToggleMeleeAttackCollision")
        assert detail(g, p, enable, "Active") == ["1"]
        assert detail(g, p, disable, "Active") == ["0"]
        assert float(detail(g, p, enable, "AttackDamage")[0]) == e["damage"]
    elif set(e) == {"seconds", "cdo_export"}:
        seconds, cdo = one(g, "delay", p, i["delay_action"])
        assert (float(seconds), int(cdo)) == (e["seconds"], e["cdo_export"])
        g.eq("Engine", e["cdo_export"], "Duration", e["seconds"])
    else:
        raise AssertionError(f"unhandled vector {case['id']}: {set(e)}")


def check_route_contracts(g):
    prefix = "Chapter2_W2_"
    for suffix, node, pin, seconds in (
        ("Cin_232", 175, "Play", 0.5),
        ("Crash_01_AL_NPC", 841, "In", 5),
        ("Town_04_NPC", 1471, "Spawn NPC (Dynamic)", 0),
        ("Town_04_NPC", 1473, "Spawn NPC (Dynamic)", 0.5),
        ("Town_04_NPC", 1632, "In", 1),
        ("Town_04_NPC", 1701, "In", 3),
        ("TOut_01_NPC", 1519, "In", 5),
        ("Oct_03_NPC", 1530, "In", 5),
    ):
        g.delay(prefix + suffix, node, "in", pin, seconds)
    for node, suffix in {
        469: "Crash_01_AL_NPC", 470: "Town_04_NPC", 471: "Town_02_NPC",
        472: "Oct_03_NPC", 474: "Town_Exit_NPC", 475: "TOut_01_NPC",
    }.items():
        assert one(g, "level", prefix + "P", node) == [prefix + suffix]
    g.target(prefix + "P", 444, "Teleport Target", 363)
    g.target(prefix + "P", 456, "Teleport Target", None)
    g.target(prefix + "P", 487, "Destination", 363)
    g.target(prefix + "P", 491, "Destination", 356)
    g.target(prefix + "P", 492, "Destination", 357)
    g.levels("Chapter2_W3_P", 720, ["Chapter2_W3_Coral_Hub", "Chapter2_W3_Coral_Hub_S"])


def route_trace(lines):
    out = []
    remaining = 0
    for line in lines:
        if remaining:
            out.append(line)
            remaining -= 1
        elif line.startswith("kismet trace ("):
            remaining = int(line.split("(")[1].split()[0])
            out.append(line)
        elif line.startswith(("witness route ", "witness fire ", "stream f",
                              "chapter travel requested ", "Chapter travel: starting ")):
            out.append(line)
    assert remaining == 0
    return out


def run(exe, lane, mode, save=None):
    env = os.environ.copy()
    if save is not None:
        env["AMR_CH2_DEPTHS_SAVE"] = str(save)
    result = subprocess.run([exe, lane, mode], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    if result.returncode:
        print(result.stdout[-120000:], end="")
        raise SystemExit(result.returncode)
    lines = result.stdout.splitlines()
    assert lines.count("script error groups 0") == 3
    assert lines.count("gameplay package reopens 0") == 3
    return lines


def digest(rows):
    return hashlib.sha256(("\n".join(rows) + "\n").encode()).hexdigest()


def main(exe, lane, *vectors):
    if lane == "vectors":
        graphs = []
        for mode in ("retained", "nrm1"):
            lines = [line for line in run(exe, "graph", mode) if line.startswith("graph ")]
            g = Graph("\n".join(lines))
            for path, count in zip(vectors, (43, 31), strict=True):
                manifest = json.loads(Path(path).read_text(encoding="utf-8"))
                cases = manifest["cases"]
                assert len({c["id"] for c in cases}) == len(cases) == count
                for c in cases:
                    try:
                        verify(g, c)
                    except (AssertionError, KeyError, ValueError, StopIteration, IndexError) as error:
                        raise AssertionError(f"{mode} {manifest['id']} {c['id']}: {error}") from error
                print(f"{mode} {manifest['id']} {count}/{count}")
            check_route_contracts(g)
            graphs.append(lines)
        assert graphs[0] == graphs[1], "reflected cooked data differs by package mode"
        print(f"Depths 74/74 in each mode, graph parity {digest(graphs[0])}")
    elif lane == "route":
        traces, slots = [], []
        with tempfile.TemporaryDirectory(prefix="ch2-depths-") as tmp:
            for mode in ("retained", "nrm1"):
                save = Path(tmp, mode)
                save.mkdir()
                lines = run(exe, lane, mode, save)
                traces.append(route_trace(lines))
                slots.append({f.name: f.read_bytes() for f in save.glob("*") if f.is_file()})
        assert any(row.startswith("witness route ") and row.endswith("Coral checkpoint") for row in traces[0])
        assert sum(row.startswith("witness fire ") for row in traces[0]) == 3
        assert sum(row.startswith("witness route ") for row in traces[0]) == 36
        assert traces[0] == traces[1], "cooked route traces differ by package mode"
        assert slots[0] and slots[0] == slots[1], "checkpoint files differ by package mode"
        print(f"Depths route parity {digest(traces[0])}, checkpoint bytes {sum(map(len, slots[0].values()))}")
    else:
        raise ValueError(f"unknown lane {lane}")


if __name__ == "__main__":
    main(*sys.argv[1:])
