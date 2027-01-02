"""Run every lab fixture in TV-0009 against the host interpreter."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import unittest


def command(case):
    i = case["inputs"]
    if "event_package_export" in i:
        if "finish_each_blocking_action" in i:
            if not i["finish_each_blocking_action"] or i["interruptions"]:
                raise ValueError(f"unhandled continuation fixture: {case['id']}")
            return ["followup", i["event_package_export"], i["world_units_per_meter"]]
        return ["decision", i["event_package_export"], *i.get("npc_position_uu", [0] * 3),
                *i.get("player_position_uu", [0] * 3), int(i.get("no_block_to_player", False)),
                int(i["self_in_player_camera_view"]), i.get("condition_index_before", 0)]
    if "hit_latch_before" in i:
        return ["player-hit", int(i["victim_player_check"]), int(i["owner_controller_resolved"]),
                int(i["compatible_brain_resolved"]), int(i["hit_latch_before"])]
    if "duration_seconds" in i:
        return ["wait", i["duration_seconds"], len(i["updates_seconds"]), *i["updates_seconds"]]
    if "targets" in i:
        return ["random", i["slot"], len(i["targets"]), i.get("rng_output", 0), *i["targets"]]
    if "executor_calls" in i:
        return ["exit", len(i["actions"]), i["cursor"], i["executor_calls"], *i["actions"]]
    if "authored_distances" in i:
        return ["scale", i["world_units_per_meter"], len(i["authored_distances"]),
                *i["authored_distances"]]
    raise ValueError(f"unknown fixture: {case['id']}")


def decode(case, row):
    expected = case["expected"]
    if "visited_slots" in expected:
        distance, variant, name, *slots = row
        result = {"visited_slots": list(map(int, slots))}
        if "dist_player" in expected:
            result.update(dist_player=int(distance), requested_event_package=name)
        else:
            result.update(condition_index_after=int(variant))
        return result
    if "ordered_effects" in expected:
        fields = {"request_approach": "standoff_uu", "wait_seconds": "seconds", "request_package": "name"}
        effects = []
        for effect in row:
            action, value = effect.split("=", 1)
            effects.append({"action": action, fields[action]: value if action == "request_package" else float(value)})
        return {"ordered_effects": effects}
    if "hit_latch_after" in expected:
        value, = row
        return {"hit_latch_after": bool(int(value))}
    if "remaining_seconds" in expected:
        return {"remaining_seconds": list(map(float, row[::2])),
                "blocking_after_update": [bool(int(value)) for value in row[1::2]]}
    if "next_slot" in expected:
        slot, draws = map(int, row)
        return {"next_slot": slot, "rng_calls": draws}
    if "executor_return" in expected:
        calls = case["inputs"]["executor_calls"]
        return {"cursor_after_call": list(map(int, row[:2 * calls:2])),
                "executor_return": [bool(int(value)) for value in row[1:2 * calls:2]],
                "executed_slots": list(map(int, row[2 * calls:]))}
    if "requested_standoff_uu" in expected:
        return {"requested_standoff_uu": list(map(float, row))}
    raise ValueError(f"unknown expectations: {case['id']}")


def find_input(setting, candidates):
    if setting:
        return Path(setting)
    for path in candidates:
        if path.exists():
            return path
    raise FileNotFoundError(f"input missing, set the corresponding environment variable: {candidates}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture", default=os.environ.get("AMR_SPHINX_TV0009"))
    args = parser.parse_args()
    ancestors = list(Path(__file__).resolve().parents)[3:6]
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / "exchange/tests/TV-0009.json" for p in ancestors])
    data = json.loads(fixture.read_text(encoding="utf-8"))
    cases = data["cases"]
    if data["id"] != "TV-0009" or len(cases) != 27 or len({c["id"] for c in cases}) != 27:
        raise ValueError("expected the 27 unique TV-0009 fixtures")
    requests = [" ".join(map(str, [case["id"], *command(case)])) for case in cases]
    completed = subprocess.run([str(args.driver.resolve()), str(packages)], check=False,
                               input="\n".join(requests) + "\n", text=True, capture_output=True)
    if completed.returncode:
        raise RuntimeError(completed.stderr)
    rows = [line.split("\t") for line in completed.stdout.splitlines()]
    if [row[0] for row in rows] != [case["id"] for case in cases]:
        raise ValueError(f"driver did not return every fixture in order: {completed.stdout}")

    def check(case, row):
        def run(test):
            test.assertEqual(decode(case, row), case["expected"])
        return run

    methods = {"test_" + c["id"].replace("-", "_"): check(c, r[1:]) for c, r in zip(cases, rows)}
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(type("TV0009", (unittest.TestCase,), methods))
    return 0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())
