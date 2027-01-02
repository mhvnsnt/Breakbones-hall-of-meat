"""Run the retail-static fight fixtures against the C++ fight agent primitives."""
import argparse
import json
import os
from pathlib import Path
import subprocess

from test_tv0009 import find_input


def test_case(case):
    inputs = case["inputs"]
    package = inputs.get("package", "Chapter1_W1_VoT_05_NPC")
    expected = case["expected"]
    if "group" in inputs:
        return ["attack", package, inputs["fight_config_export"], inputs["variant"], inputs["draw"],
                int(inputs["group"] == "far"), int(inputs["delay_eligible"]),
                int(inputs["brain_blocked"]), int(inputs["near_in_range"])], [
                    expected["slot"] if expected["slot"] is not None else -1,
                    int(expected["draw_consumed"]), expected["event_package"] or "",
                ]
    if "health" in inputs:
        return ["health", package, inputs["pawn_export"], inputs["health"]], [
            expected["selected_export"] or 0, *([expected["threshold"]] if "threshold" in expected else []),
        ]
    if "draw" in inputs:
        return ["misc", package, inputs["fight_config_export"], inputs["variant"], inputs["draw"],
                inputs["lower_squared"], inputs["upper_squared"], inputs["remaining"]], [
                    expected["misc_slot"] if expected["misc_slot"] is not None else -1,
                    expected["remaining_after"],
                ]
    return ["continuation", inputs["type"], inputs["current_cursor"], inputs["parent_slot_count"]], [
        expected[key] if expected[key] is not None else -1 for key in ("saved_cursor", "resumed_cursor")
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture")
    args = parser.parse_args()
    ancestors = Path(__file__).resolve().parents
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / "exchange/tests/TV-0009-fight-runtime.json" for p in ancestors])
    if not packages or not fixture:
        parser.error("fight runtime fixtures and unpacked packages are required")
    cases = json.loads(fixture.read_text(encoding="utf-8"))["cases"]
    payload, expected = [], {}
    for case in cases:
        command, result = test_case(case)
        payload.append(" ".join(map(str, [case["id"], *command])))
        expected[case["id"]] = list(map(str, result))
    run = subprocess.run([str(args.driver.resolve()), str(packages)], input="\n".join(payload) + "\n",
                         text=True, capture_output=True, check=True)
    for line in run.stdout.splitlines():
        case_id, *actual = line.split("\t")
        result = expected.pop(case_id)
        if case_id.startswith(("eyepot-", "madcap-")):
            actual = actual[:len(result)]
        if actual != result:
            raise AssertionError(f"{case_id}: expected {result}, got {actual}")
    if expected:
        raise AssertionError(f"cases missing: {list(expected)}")
    print(f"TV-0009-fight-runtime passed {len(cases)}/{len(cases)}")


if __name__ == "__main__":
    main()
