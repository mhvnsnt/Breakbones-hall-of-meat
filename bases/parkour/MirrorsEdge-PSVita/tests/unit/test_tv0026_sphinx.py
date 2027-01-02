"""Run the TV-0026-sphinx strikeback vectors against the compiled VoT_05 image."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from test_tv0009 import find_input

# The head-look cases run as the amr_unit_tests case
# w1_tv0026_head_look_reuses_current_enemy_or_returns_none.
HEAD_LOOK = {"head-look-reuses-current-enemy", "head-look-missing-brain-or-target"}


def commands(case):
    """One driver line per condition variant, with the expected fields."""
    i, e = case["inputs"], case["expected"]
    variants = i.get("grunt_fight_condition_variants", [i.get("grunt_fight_condition_variant", 0)])
    previous = i.get("previous_combo_count", 0)
    times = i.get("hit_times")
    previous_time = 0.0
    if times is None:
        # Continue a streak on the same tracked pawn after `elapsed`.
        previous_time = 1.0
        times = [previous_time + i["elapsed"]]
    run_exit = "count_after_exit" in e
    lines = []
    for n, variant in enumerate(variants):
        want = {"rng_draws": str(e.get("rng_draws", 0))}
        if "matching_rows_by_variant" in e:
            want["matching"] = str(e["matching_rows_by_variant"][n])
        counts = e.get("counts", [e["count"]] * len(times) if "count" in e else None)
        if "count_before_exit" in e:
            counts = [e["count_before_exit"]]
        if counts is not None and "combo_count" not in e:
            want["counts"] = ",".join(map(str, counts))
        if "combo_count" in e:
            want["counts"] = ",".join("0" for _ in times)
        message = e.get("message") or e.get("queued_message")
        want["message"] = f"{message['weapon_type']},{int(message['is_shield'])}" if message else "-"
        if "latch" in e:
            want["latch"] = str(int(e["latch"]))
        if "package_export_after_dispatch_and_execute" in e:
            want["package_export"] = str(e["package_export_after_dispatch_and_execute"])
            want["package_slot"] = str(e["runtime_package_slot"])
        if run_exit:
            want["count_after_exit"] = str(e["count_after_exit"])
            want["latch_after_exit"] = str(int(e["latch_after_exit"]))
        args = [variant, i["weapon_type"], int(i["is_shield"]), i.get("shield_index", -1), previous,
                previous_time, int(i.get("strikeback_active", False)), i.get("roll", 99), int(run_exit),
                len(times), *times]
        lines.append((f"{case['id']}#{n}", ["strikeback", *args], want))
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture")
    args = parser.parse_args()
    ancestors = Path(__file__).resolve().parents
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / "exchange/tests/TV-0026-sphinx.json" for p in ancestors])
    if not packages or not fixture:
        parser.error("TV-0026-sphinx and unpacked packages are required")
    cases = [c for c in json.loads(fixture.read_text(encoding="utf-8"))["cases"] if c["id"] not in HEAD_LOOK]
    lines = [line for case in cases for line in commands(case)]
    payload = [" ".join(map(str, [name, *command])) for name, command, _ in lines]
    expected = {name: want for name, _, want in lines}
    run = subprocess.run([str(args.driver.resolve()), str(packages)], input="\n".join(payload) + "\n",
                         text=True, capture_output=True, check=True)
    failures = 0
    for line in run.stdout.splitlines():
        case_id, *fields = line.split("\t")
        actual = dict(field.split("=", 1) for field in fields)
        for key, want in expected.pop(case_id).items():
            if actual.get(key) != want:
                failures += 1
                print(f"{case_id}: {key} expected {want} got {actual.get(key)}")
    for case_id in expected:
        failures += 1
        print(f"{case_id}: no result")
    print(f"TV-0026-sphinx strikeback passed {len(lines) - failures}/{len(lines)}" if not failures else "")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
