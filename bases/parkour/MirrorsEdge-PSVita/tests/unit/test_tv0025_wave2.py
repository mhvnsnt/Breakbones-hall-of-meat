"""Run the TV-0025-wave2 package-flow vectors against the compiled VoT_05 image."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from test_tv0009 import find_input

# The receiver vectors run as amr_unit_tests cases (w1_tv0025_*,
# sphinx_tv0025_*). The factory/config case is checked against the Kismet
# trace. Head-control dispatch needs a pawn mesh with head controls; the
# GetLookatPawn getter it calls is covered by w1_tv0026_head_look_*.
NOT_FLOW = {
    "two-regular-factories-select-primary-shared-archetype",
    "toggle-actor-deactivate-retains-instance-and-hp",
    "toggle-actor-activates-and-sets-both-hp-fields",
    "target-enable-has-signed-array-bounds",
    "head-control-toggles-tracking-by-name",
    "announce-team-scan-gates-second-grunt",
    "strikeback-effect-flags-pack-and-clear",
}


def listed(value):
    if isinstance(value, bool):
        return str(int(value))
    if isinstance(value, list):
        return ",".join(listed(v) for v in value)
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return str(value)


def command(case):
    i = case["inputs"]
    rng = i.get("rng") or [0]
    return ["flow", i["package_export"], int(i.get("no_block", 1)), int(i.get("in_camera", 1)),
            i.get("announced_count", 0), int(i.get("last_hit", 0)), i.get("distance", 0),
            i.get("angle_result", 0), rng[0]]


def expectations(case):
    e = dict(case["expected"])
    if "pawn_clips" in e:
        e["clips"] = e.pop("pawn_clips")
    if "target_socket_enabled" in e and not isinstance(e["target_socket_enabled"], list):
        pass
    for key in ("blocks", "start_time", "counter_delta_from_package"):
        e.pop(key, None)
    if "next_package" not in e:
        e["next_package"] = 0
    return {k: listed(v) for k, v in e.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture")
    args = parser.parse_args()
    ancestors = Path(__file__).resolve().parents
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / "exchange/tests/TV-0025-wave2.json" for p in ancestors])
    if not packages or not fixture:
        parser.error("TV-0025-wave2 and unpacked packages are required")
    cases = [c for c in json.loads(fixture.read_text(encoding="utf-8"))["cases"] if c["id"] not in NOT_FLOW]
    payload = [" ".join(map(str, [c["id"], *command(c)])) for c in cases]
    expected = {c["id"]: expectations(c) for c in cases}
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
    print(f"TV-0025-wave2 flows passed {len(cases) - failures}/{len(cases)}" if not failures else "")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
