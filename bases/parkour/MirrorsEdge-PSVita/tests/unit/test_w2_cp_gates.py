"""Check the lab vectors against cooked links and the real Kismet VM."""
import hashlib
import json
import math
import os
import re
import shlex
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

MAP, PAD, CP3, CP7, EXIT = (
    "Chapter1_W2_" + p for p in ("P", "CP_02_S", "CP_03_NPC", "CP_07_NPC", "CP_07_S")
)
MASK = (1 << 32) - 1
DISABLED, PIG = 0x40000000, 0x10000000


def run(exe, lane, mode, tape=""):
    with tempfile.TemporaryDirectory(prefix="amr-w2-cp-") as save:
        env = dict(os.environ, AMR_W2_CP_SAVE_DIR=save)
        p = subprocess.run([exe, lane, mode], input=tape, text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        if p.returncode == 77:
            raise SystemExit(77)
        if p.returncode or "script error groups 0\n" not in p.stdout or "gameplay package reopens 0\n" not in p.stdout:
            print(p.stdout, end="")
            raise AssertionError(f"{lane} {mode} did not qualify")
        if lane == "cp3":
            assert "checkpoint write OK" in p.stdout and any(Path(save).iterdir()), "no checkpoint save"
        return p.stdout


def parity(exe):
    # Compare deterministic gameplay lines, not wall-clock timings, paths to
    # temp directories or sizes/read counts that differ by package mode.
    for lane in ("cp3", "cp7"):
        normalized = []
        for mode in ("retained", "nrm1"):
            log = run(exe, lane, mode)
            lines = [line.strip() for line in log.splitlines()]
            lines = [line for line in lines if line.startswith(("cp witness ", "stream f", "matinee "))
                     or re.match(r"f[0-9]+ ", line)]
            assert any(line.startswith("cp witness") for line in lines)
            assert any(re.match(r"f[0-9]+ attach ", line) for line in lines), "missing VM trace"
            normalized.append("\n".join(lines).encode())
            print(f"{lane} {mode}: script error groups 0, gameplay package reopens 0")
        assert normalized[0] == normalized[1], f"{lane} retained and NRM1 differ"
        digest = hashlib.sha256(normalized[0]).hexdigest()
        print(f"{lane}: byte-for-byte gameplay trace parity ({len(normalized[0])} bytes, SHA-256 {digest})")


def rng_tape(cases):
    lines, seeds = [], {}
    for case in cases:
        key = case["id"].split("-", 1)[0]
        if not key.startswith("R") or key == "R03":
            continue
        x = case["inputs"]
        if key == "R13":
            lines.append(f'{key} {x["previous_state"]}')
            continue
        # The LCG is invertible modulo 2**32. Drive the real RNG to a
        # preimage of the lab's requested 15-bit draw, without mocking it.
        draw = x["draw_if_requested"]
        seed = 0x715D if draw is None else (((draw << 16) - 2531011) * pow(214013, -1, 1 << 32)) & MASK
        seeds[key] = seed
        flags, saved = x["flags"], x["auto_disabled_indices"]
        lines.append(" ".join(map(str, [key, seed, int(x["reset"]), int(x["pulse_in"]),
                                       int(x["looping"]), int(x["auto_disable"]),
                                       len(flags), len(saved), x["indices_count"], *flags, *saved])))
    return "\n".join(lines) + "\n", seeds


class Cooked:
    def __init__(self, log):
        self.nodes = defaultdict(lambda: {"fields": {}, "ins": {}, "outs": {}, "vars": {}})
        self.serials = []
        self.rng = {}
        for line in log.splitlines():
            if not line.startswith("cp "):
                continue
            _, kind, *args = shlex.split(line)
            if kind == "meta":
                self.meta = list(map(int, args))
            elif kind == "rng":
                self.rng[args[0]] = list(map(int, args[1:]))
            elif kind == "serial":
                self.serials.append((args[0], args[1], *map(int, args[2:])))
            else:
                package, index, *rest = args
                n = self.nodes[package, int(index)]
                if kind == "node":
                    n["cls"], n["name"], n["outer"] = rest
                if kind == "input":
                    pin, label, entry, delay = rest
                    n["ins"][int(pin)] = (label, int(entry), float(delay))
                if kind == "output":
                    pin, label, disabled, pig, linked, *edges = rest
                    n["outs"][int(pin)] = (label, int(disabled) | int(pig), int(linked),
                                           [list(map(int, edges[i:i+2])) for i in range(0, len(edges), 2)])
                if kind == "field":
                    n["fields"][rest[0]] = rest[1]
                if kind == "var":
                    n["vars"][rest[0]] = list(map(int, rest[1:]))

    def out(self, pkg, id, label=0):
        outs = self.nodes[pkg, id]["outs"]
        return (outs[label] if isinstance(label, int) else
                next(x for x in outs.values() if x[0] == label))[3]

    def linked(self, pkg, id, label):
        return next(x[2] for x in self.nodes[pkg, id]["outs"].values() if x[0] == label)

    def label_for_finish(self, pkg, parent, finish):
        return next(row[0] for row in self.nodes[pkg, parent]["outs"].values() if row[2] == finish)

    def pin(self, pkg, id, i=0):
        return self.nodes[pkg, id]["ins"][i]

    def field(self, pkg, id, field, convert=int):
        return convert(self.nodes[pkg, id]["fields"][field])

    def vars(self, pkg, id, tag):
        return self.nodes[pkg, id]["vars"][tag]

    def delayed(self, pkg, id, label=0):
        return [[target, pin, self.pin(pkg, target, pin)[2]] for target, pin in self.out(pkg, id, label)]

    def reached(self, pkg, entry, target):
        seen, pending = set(), [entry]
        while pending:
            n = pending.pop()
            if n == target:
                return True
            if n in seen:
                continue
            seen.add(n)
            pending.extend(t for row in self.nodes[pkg, n]["outs"].values() for t, _ in row[3])
        return False

    def threshold(self, pkg, id, n):
        assert self.field(pkg, id, "ValueB") == n
        assert self.field(pkg, id, "ValueA") == 0
        assert self.field(pkg, id, "IncrementAmount") == 1
        assert all(not row[3] for row in self.nodes[pkg, id]["outs"].values() if row[0] != "A == B")


def check_case(g, case, coverage, seeds):
    key = case["id"].split("-", 1)[0]
    x, e = case["inputs"], case["expected"]
    out, pin, fld = g.out, g.pin, g.field
    if key == "M01":
        assert g.meta == [e[k] for k in ("version", "header_size", "names", "imports", "exports")]
        assert [n for n, c, _, _ in g.serials if c.startswith("SeqAct_ActorFactory")] == e["factory_candidates"]
    elif key == "M02":
        assert coverage["scope"] == "complete metadata tables, not complete export payloads"
        lo, hi = coverage["unavailable_byte_ranges_half_open"][0]
        assert [lo, hi] == e["unavailable_range"]
        gaps = [(i, n, c) for i, (n, c, at, size) in enumerate(g.serials, 1) if at < hi and lo < at + size]
        assert [i for i, _, _ in gaps] == coverage["unreadable_exports"]
        assert len(gaps) == e["unreadable_export_serial_ranges"]
        assert (not any(n == "Main_Sequence" for _, n, _ in gaps)) == e["main_sequence_body_readable"]
        assert (not any(c == "WorldInfo" for _, _, c in gaps)) == e["world_info_body_readable"]
    elif key == "C01":
        assert fld(MAP, x["touch"], "Originator") == e["originator"]
        assert out(MAP, x["touch"]) == [[e["save"], 0]] and pin(MAP, e["save"])[0] == "Save"
        [[sender, subpin]] = out(MAP, e["save"], "Finished")
        assert subpin == 0
        assert fld(MAP, sender, "EventName", str) == fld(CP3, e["receiver"], "EventName", str) == e["then_send"]
        assert out(CP3, e["receiver"]) == [e["eye_pot_matinee"]]
        assert g.reached(CP3, pin(CP3, *e["eye_pot_matinee"])[1], 2802)
    elif key == "C02":
        assert fld(CP3, x["touch"], "Originator") == e["originator"]
        assert out(CP3, x["touch"]) == [e["prefab_input"]]
        assert pin(CP3, *e["prefab_input"])[1] == e["activated"]
        assert out(CP3, e["activated"]) == [e["trigger_fight"]]
        assert (pin(CP3, *e["trigger_fight"])[0].startswith("Spawn")) == e["spawn"]
    elif key == "C03":
        gate, door = (v[0] for v in e["outward_links"])
        assert fld(PAD, x["event"], "Originator") == x["originator"]
        assert out(PAD, x["event"]) == e["outward_links"] and fld(PAD, x["event"], "MaxTriggerCount") == 0
        assert fld(PAD, gate, "bOpen") and fld(PAD, gate, "CurrentCloseCount") == fld(PAD, gate, "AutoCloseCount") == 1
        assert out(PAD, gate) == e["first_gate_order"] and not e["second_gate_order"]
        assert ([door, 0] not in out(PAD, gate) and [door, 0] in out(PAD, x["event"])) == e["sibling_1018_on_both"]
    elif key == "C04":
        assert g.vars(PAD, x["matinee"], "Data") == [e["data_export"]]
        assert math.isclose(fld(PAD, e["data_export"], "InterpLength", float), e["length_near_s"], abs_tol=1e-5)
        assert bool(fld(PAD, x["matinee"], "bShowSkipUI") and fld(PAD, x["matinee"], "bIsSkippable")) == e["skip_hint"]
        assert out(PAD, x["matinee"], "Completed") == e["completed"]
    elif key == "C05":
        assert [sender for sender, _, _ in e["routes"]] == x["sends"]
        for sender, receiver, links in e["routes"]:
            assert fld(PAD, sender, "EventName", str) == fld(CP3, receiver, "EventName", str)
            assert out(CP3, receiver) == links
        for seq, input_, factory in ((2510, 0, 2791), (2520, 5, 2807), (2521, 2, 2813)):
            assert g.reached(CP3, pin(CP3, seq, input_)[1], factory)
    elif key == "C06":
        for src in x["sources"]:
            assert out(CP3, src, "NPC Dead") == [[2986, 0]]
        g.threshold(CP3, 2986, e["threshold"])
        finish = [n for n, _ in out(CP3, 2986, "A == B")]
        assert [finish if i == e["threshold"] else [] for i in (1, 2)] == e["output_after_each"]
        assert g.linked(CP3, 2524, "CP3 Room 1 DONE") == finish[0]
        first, second = e["done_output"]
        assert out(CP3, 2524, "CP3 Room 1 DONE") == [[first, 0]]
        assert out(CP3, first) == [[second, 0]]
        assert g.reached(CP3, first, 3007) == e["room2_start"]
    elif key == "C07":
        assert fld(CP3, x["touch"], "Originator") == x["originator"]
        assert out(CP3, x["touch"])[0] == [2524, 1]
        assert out(CP3, pin(CP3, 2524, 1)[1]) == e["first"]
        gate = e["first"][1][0]
        assert fld(CP3, gate, "bOpen") and fld(CP3, gate, "AutoCloseCount") == fld(CP3, gate, "CurrentCloseCount") == e["gate_passes"]
        assert out(CP3, gate) == [[2957, 0], [2893, 0]] and out(CP3, 2893, "Finished") == [[gate, 0]]
        assert [0, fld(CP3, 2893, "Duration", float)] == e["selection_attempt_times_s_from_gate_entry"]
        assert (fld(CP3, gate, "CurrentCloseCount") >= 3) == e["third_gate_pass"]
    elif key == "C08":
        assert all(out(CP3, src, "NPC Dead") == [[2988, 0], [2987, 0]] for src in x["sample_dead_sources"])
        assert len(g.nodes[CP3, x["switch"]]["outs"]) == 3
        g.threshold(CP3, 2988, 1)
        bonus, off = e["bonus_switch_after_each"]
        assert off is None and out(CP3, 2988, "A == B") == [[bonus, 0]]
        assert [out(CP3, bonus, i) for i in range(2)] == e["bonus_ordered_alternatives"]
    elif key == "C09":
        assert out(CP3, x["source"], "NPC Dead") == e["ordered"]
        assert (pin(CP3, *e["ordered"][1])[0] == "Trigger Fight Behavior") == e["second_eye_pot_is_fight_not_spawn"]
    elif key == "C10":
        assert len(x["selected_death_sources"]) == e["threshold"]
        assert all([2987, 0] in out(CP3, n, "NPC Dead") for n in x["selected_death_sources"])
        g.threshold(CP3, 2987, e["threshold"])
        assert out(CP3, 2987, "A == B") == [[e["finish"], 0]]
        assert g.linked(CP3, 2524, "CP3 Room 2 DONE") == e["finish"]
        a, b, c = e["emitter_order"]
        assert out(CP3, 2524, "CP3 Room 2 DONE") == [[a, 0]]
        assert pin(CP3, a)[2] == e["then_input_delay_s"]
        assert fld(CP3, a, "EventName", str) == "CP_03_Open_Door"
        assert out(CP3, a) == [[b, 0]] and out(CP3, b) == [[c, 0]]
    elif key == "C11":
        assert fld(MAP, e["receiver"], "EventName", str) == fld(CP3, 2789, "EventName", str) == x["event"]
        assert out(MAP, e["receiver"]) == [[636, 1]] and pin(MAP, 636, 1)[0] == "Turn Off"
        assert fld(MAP, g.vars(MAP, 636, "Target")[0], "ObjValue") == e["turn_off"]
        assert out(MAP, 636) == [[578, 1]] and pin(MAP, 578, 1)[0] == "Unload"
        assert fld(MAP, 578, "UnloadLevel", str) == e["unload"]
        assert out(MAP, 578, "Finished") == [[e["finish"], 0]]
        assert g.label_for_finish(MAP, 733, e["finish"]) == e["output_label"]
    elif key == "C12":
        assert fld(CP7, x["touch"], "Originator") == x["originator"]
        assert out(CP7, x["touch"])[0] == [e["container"], 0]
        assert pin(CP7, e["container"])[1] == e["entry"]
        assert g.delayed(CP7, e["entry"]) == e["authored_target_input_delay"]
    elif key == "C13":
        assert all(out(CP7, n, "Destroyed" if n < 4370 else "NPC Dead") ==
                   [[5140, 0], [5139, 0]] for n in x["destruction_or_deaths"])
        counts = e["counts_after_each"]
        assert counts == [[i, i] for i in range(1, len(x["destruction_or_deaths"])+1)]
        g.threshold(CP7, e["hinge"], counts[-1][0])
        assert g.delayed(CP7, e["hinge"], "A == B") == e["reinforcement_target_input_delay"]
    elif key == "C14":
        for hive in (4367, 4368, 4369):
            assert [n for n, _ in out(CP7, hive, "Destroyed")] == e["hive_output_counters"]
            assert [n for n, _ in out(CP7, hive, "NPC Dead")] == e["direct_fly_death_counters"]
    elif key == "C15":
        finish, parent, sender, receiver, toggle, matinee = e["finish_chain"]
        g.threshold(CP7, 5139, e["counter_after"])
        assert x["counter_before"] + int(x["one_more_connected_event"]) == e["counter_after"]
        assert out(CP7, 5139, "A == B") == [[finish, 0]]
        assert [row[3] for row in g.nodes[CP7, parent]["outs"].values() if row[2] == finish] == [[[sender, 0]]]
        assert fld(CP7, sender, "EventName", str) == fld(EXIT, receiver, "EventName", str)
        assert out(EXIT, receiver) == [[toggle, 0]] and pin(EXIT, toggle)[0] == "Turn On"
        assert fld(EXIT, g.vars(EXIT, toggle, "Target")[0], "ObjValue") == e["turn_on_target"]
        assert out(EXIT, toggle) == [[matinee, 0]]
        assert g.vars(EXIT, matinee, "Data") == [e["interp_data"]]
        assert math.isclose(fld(EXIT, e["interp_data"], "InterpLength", float), e["interp_length_s"], rel_tol=1e-7)
    elif key == "H01":
        for j, hive in enumerate((4367, 4368, 4369)):
            assert fld(CP7, g.vars(CP7, hive, "Spawn Number")[0], "IntValue") == x["spawn_number"]
            timer = 4948 + 6*j
            # Follow Turn On -> set enabled -> timer -> not destroyed ->
            # enabled -> SpawnNumber > threshold -> toggle -> factory.
            entry = pin(CP7, hive)[1]
            enable = out(CP7, entry)[1][0]
            assert fld(CP7, enable, "DefaultValue") == x["enabled"]
            assert out(CP7, enable) == [[timer+i, 0] for i in range(3)]
            rejected = []
            for i in range(3):
                [[destroyed, _]] = out(CP7, timer+i, "Finished")
                assert not out(CP7, destroyed, "True")
                [[enabled, _]] = out(CP7, destroyed, "False")
                assert not out(CP7, enabled, "False")
                [[comparison, _]] = out(CP7, enabled, "True")
                before = fld(CP7, comparison, "ValueB")
                [[toggle, _]] = out(CP7, comparison, "A > B")
                if x["spawn_number"] <= before:
                    rejected.append(before)
                else:
                    assert out(CP7, toggle) == [[e["factories"][j], 0]]
                    assert pin(CP7, hive)[2] + fld(CP7, timer+i, "Duration", float) == e["nominal_total_delays_from_5179_s"][j]
            assert rejected == e["rejected_slot_thresholds"]
    elif key == "H02":
        assert g.nodes[CP7, x["death"]]["outer"] == str(x["hive"])
        delay = e["respawn_delay_export"]
        assert out(CP7, x["death"]) == [[g.linked(CP7, x["hive"], "NPC Dead"), 0], [delay, 0]]
        assert fld(CP7, delay, "Duration", float) == e["delay_s"]
        assert out(CP7, delay, "Finished") == out(CP7, 4948, "Finished")
        assert g.reached(CP7, delay, e["replacement_factory"])
        assert not out(CP7, 5106, "True") and not out(CP7, 5107, "False") and e["only_if_enabled_and_not_destroyed"]
        assert [n for n, _ in out(CP7, x["hive"], "NPC Dead")] == e["encounter_counters"]
    elif key == "H03":
        setter, flag = e["set_destroyed"]
        assert out(CP7, x["destroyed_event"]) == [[setter, 0], [e["emit_destroyed"], 0]]
        assert g.vars(CP7, setter, "Target") == [flag] and fld(CP7, setter, "DefaultValue")
        assert g.linked(CP7, x["hive"], "Destroyed") == e["emit_destroyed"]
        assert [n for n, _ in out(CP7, x["hive"], "Destroyed")] == e["encounter_counters"]
        assert out(CP7, x["pending_respawn_timer"], "Finished") == [[e["reject_respawn_at"], 0]]
        [named] = g.vars(CP7, e["reject_respawn_at"], "Bool")
        assert fld(CP7, named, "FindVarName", str) == fld(CP7, flag, "VarName", str)
        assert not out(CP7, e["reject_respawn_at"], "True") and e["replacement_factory"] is None
    elif key == "R03":
        outs = g.nodes[CP3, 2957]["outs"]
        assert [r[3] for r in outs.values()] == [[[2512, 0]], [[2517, 0]], [[2511, 0]]]
        assert all(not r[1] for r in outs.values())
        assert [out(CP3, 2957, i) for i in x["chosen_indices"]] == e["ordered_targets"]
        for switch in (2956, 2957):
            assert fld(CP3, switch, "bAutoDisableLinks") and not fld(CP3, switch, "bLooping")
            assert not g.vars(CP3, switch, "Active Link")
    elif key == "R13":
        draw, following = g.rng[key]
        assert draw == e["draw"]
        assert following == e["state_after"]
    elif key.startswith("R"):
        selected, following, n, *tail = g.rng[key]
        assert (None if selected < 0 else selected) == e["selected_index"]
        assert tail[:n] == e["auto_disabled_indices"]
        linked = x["indices_count"]
        assert tail[n:n+linked] == (e["linked_int_writes"] or [0]*linked)
        state = seeds[key]
        for _ in range(e["rng_draws"]):
            state = (state * 214013 + 2531011) & MASK
        assert following == state
        flags = list(x["flags"])
        if x["reset"] or x["looping"] and x["auto_disable"] and all(f & (DISABLED | PIG) for f in flags):
            for i in x["auto_disabled_indices"]:
                flags[i] &= ~DISABLED
        if selected >= 0 and x["auto_disable"]:
            flags[selected] |= DISABLED
        assert tail[n+linked:] == flags
    else:
        raise AssertionError(f"unimplemented vector {key}")


def main():
    exe, *args = sys.argv[1:]
    if args == ["parity"]:
        parity(exe)
        return
    vector_path, coverage_path, mode = args
    doc = json.loads(Path(vector_path).read_text(encoding="utf-8-sig"))
    coverage = json.loads(Path(coverage_path).read_text(encoding="utf-8-sig"))
    assert doc["id"] == "TV-0030-w2-cp-gates" and doc["retail_sha256"] == coverage["retail_sha256"]
    tape, seeds = rng_tape(doc["cases"])
    cooked = Cooked(run(exe, "cp-vectors", mode, tape))
    assert len({c["id"] for c in doc["cases"]}) == len(doc["cases"]) == 33
    for case in doc["cases"]:
        try:
            check_case(cooked, case, coverage, seeds)
        except Exception as exc:
            raise AssertionError(case["id"]) from exc
        print(f'{case["id"]} PASS')
    print(f'{doc["id"]} 33/33 {mode}')


if __name__ == "__main__":
    main()
