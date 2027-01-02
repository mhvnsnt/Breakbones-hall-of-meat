"""Run TV-0013 and TV-0014 from the lab against the C++ host adapters."""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess

from test_tv0009 import find_input


def serial(value):
    return int(value) if isinstance(value, bool) else value


def array(values):
    return [len(values), *values]


def admission(inputs, expected):
    def group(value):
        return int(value == "far")

    if "preference" in inputs:
        return ["admit", inputs["preference"] == "near", inputs["near_count"], inputs["far_count"],
                inputs["near_cap"], inputs["far_cap"]], {0: group(expected["group"])}
    if "team_type" in inputs or "configured" in inputs:
        fields = {0: expected["draws"]}
        if "elapsed_seconds" in expected:
            fields[1] = expected["elapsed_seconds"]
        return ["seed", inputs.get("team_type", 0), inputs.get("configured", True),
                inputs.get("group_delay", 0), inputs.get("raw_draw", 0)], fields
    if "misc_winner" in inputs:
        return ["priority", inputs["initialized"], inputs["misc_winner"], inputs["ordinary_ready"]], {
            0: expected["tag"], 1: expected["misc_draws"], 2: expected["ordinary_draws"],
        }
    if "elapsed" in inputs:
        fields = {0: expected["ordinary_draws"]}
        for key, index in (("elapsed", 1), ("last_attack_stamped", 2), ("selected", 3)):
            if key in expected:
                fields[index] = expected[key] if expected[key] is not None else ""
        return ["ordinary", inputs.get("variant", 0), group(inputs["group"]), inputs["elapsed"],
                inputs["delta"], inputs["delay"], inputs.get("draw_mod_100", 0), inputs.get("weights") == []], fields
    if "enabled" in inputs:
        fields = {0: expected.get("shuffled", True), 1: expected["remaining"]}
        for key, index in (("permutation_draws", 2), ("far", 3), ("near", 4), ("passes", 5)):
            if key in expected:
                fields[index] = ",".join(expected[key]) if isinstance(expected[key], list) else expected[key]
        return ["shuffle", inputs["enabled"], inputs["remaining"], inputs["delta"],
                inputs.get("backup_delay", 0), *array(inputs.get("far", [])), *array(inputs.get("near", [])),
                *array([])], fields
    if "draws" in inputs:
        return ["shuffle", True, 0, 1, 0, *array(inputs["group"]), *array([]), *array(inputs["draws"])], {
            2: expected["permutation_draws"], 3: ",".join(expected["result"]),
        }
    if "primary_active" in inputs:
        return ["count", inputs["primary_active"], inputs["primary_has_target"],
                inputs["linked_active_team_with_target_attack_count"],
                *array([int(row["attack_process"]) for row in inputs["primary_current_packages"]])], {
                    0: expected["attacking"],
                }
    if "queued" in inputs:
        return ["damage", inputs["queued"], inputs["valid_damage"]], {0: expected["accepted"], 1: expected["drained"]}
    if "transfer_ready_on_wait_release" in inputs:
        return ["phase-transfer"], {0: ",".join(expected["order"])}
    if "prequeued" in inputs:
        return ["phase-messages", *array(inputs["prequeued"])], {
            0: ",".join(expected["order"]), 1: expected["pending_count_after"],
        }
    if "damage_posted_after_this_think_drained" in inputs:
        return ["phase-late"], {
            0: expected["this_think_dispatch"], 1: expected["subsequent_ordinary_think_can_dispatch"],
        }
    if "animation_wait" in inputs:
        first = inputs["events"][0] == "anim_end"
        return ["anim", first], {i: value for i, value in enumerate(expected.values())}
    return ["trigger", *array([entry[1] if entry[0] == "eval" else entry[0] for entry in inputs["events"]])], {
        i: value if value is not None else "-" for i, value in enumerate(expected["returns"])
    }


def motion(inputs, expected):
    def values(vals):
        return dict(enumerate(vals))

    if "speed_lane" in inputs:
        fields = {1: expected["desired_speed"]}
        if "divisor" in expected:
            fields[0] = expected["divisor"]
        return ["speed", inputs["speed_lane"], inputs.get("physics_mode", 1), inputs.get("requested_speed", 0),
                inputs.get("world_scale", 1), inputs.get("mode_speed", 1)], fields
    if "kaim_direction" in inputs:
        return ["vector", *inputs["kaim_direction"]], values(expected["ue_direction"])
    if "accel_rate" in inputs:
        return ["acceleration", *inputs["ue_direction"], inputs["accel_rate"]], values([
            *expected["acceleration"], expected["velocity_written"], expected["location_written"],
        ])
    if "rotation_rate" in inputs:
        return ["yaw-step", *inputs["rotation_rate"], inputs["delta_seconds"], inputs["current_yaw"],
                inputs["desired_yaw"], inputs["controller_allows_rotation"], inputs["forced_rotation"]], \
            values([*expected["max_steps"], expected["next_yaw"]])
    if "initial_physics_mode" in inputs:
        return ["physics-init", inputs["valid_pawn"], inputs["initial_physics_mode"]], \
            values([expected["mode_request"], expected["secondary"], *expected["normal"]]
                   if expected.get("mode_request") is not None else [-1])
    if "explicit_heading_deg" in inputs:
        return ["heading", inputs["explicit_heading_deg"], inputs["current_pitch"], inputs["current_roll"]],             values(expected["desired_rotation"])
    if "target" in inputs:
        return ["candidate", *inputs["target"], *inputs["approach"], inputs["dist"], inputs["world_scale"], 0],             values([*expected["candidate"], expected["candidate_index"]])
    if "blocked_indices" in inputs:
        return ["candidate", 0, 0, 0, 1, 0, 0, 3, 100, inputs["first_clear_index"]], {
            3: expected["selected_index"], **{5 + i: v for i, v in enumerate(expected["tried_yaw_offsets_uu"])},
        }
    if "all_eleven_candidates_rejected" in inputs:
        return ["candidate", 0, 0, 0, 1, 0, 0, 3, 100, -1], {4: expected["return_ground_adjusted_original"]}
    if "planar_distance" in inputs:
        return ["timeout", inputs["planar_distance"], inputs["speed"], inputs["world_scale"]],             values([expected["timeout"], expected["elapsed"], expected["refresh_elapsed"]])
    if "refresh_interval" in inputs:
        return ["refresh", inputs["refresh_interval"], inputs["refresh_elapsed"], inputs["goal_planar_shift"],
                inputs["tolerance_radius"], inputs["world_scale"]],             values([expected["refresh_check"], expected["resubmit"]])
    if "in_fight_state" in inputs:
        return ["distress", inputs["in_fight_state"]], {0: expected["state_change"]}
    return ["move-status", inputs.get("elapsed", 0), inputs.get("timeout", 0), inputs["arrived"],
            inputs["collision_stop"], inputs.get("route_failure", inputs.get("route_failed", False))],         {0: expected["pending"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("fixture_id", choices=["TV-0013", "TV-0014"])
    parser.add_argument("--packages", default=os.environ.get("AMR_SPHINX_PACKAGES"))
    parser.add_argument("--fixture")
    args = parser.parse_args()
    ancestors = Path(__file__).resolve().parents
    packages = find_input(args.packages, [p / "amr-data/packages-all" for p in ancestors])
    fixture = find_input(args.fixture, [p / f"exchange/tests/{args.fixture_id}.json" for p in ancestors])
    if not packages or not fixture:
        parser.error("unpacked packages and lab fixtures are required")
    mapper, prefix = (admission, "admission-") if args.fixture_id == "TV-0013" else (motion, "motion-")
    cases = json.loads(fixture.read_text(encoding="utf-8"))["cases"]
    commands, expectations = [], {}
    for case in cases:
        command, fields = mapper(case["inputs"], case["expected"])
        row = [case["id"], prefix + command[0], *command[1:]]
        commands.append(" ".join(str(serial(value)) for value in row))
        expectations[case["id"]] = fields
    run = subprocess.run([str(args.driver.resolve()), str(packages)], input="\n".join(commands) + "\n",
                         text=True, capture_output=True)
    if run.returncode:
        raise RuntimeError(f"fixture driver exited {run.returncode}\n{run.stderr}\n{run.stdout}")
    for line in run.stdout.splitlines():
        case_id, *actual = line.split("\t")
        for index, value in expectations.pop(case_id).items():
            value = serial(value)
            matches = math.isclose(float(actual[index]), value, rel_tol=1e-6, abs_tol=1e-6)                 if isinstance(value, (int, float)) else actual[index] == value
            if not matches:
                raise AssertionError(f"{case_id} field {index}: expected {value}, got {actual[index]}")
    if expectations:
        raise AssertionError(f"cases missing: {list(expectations)}")
    print(f"{args.fixture_id} passed {len(cases)}/{len(cases)}")


if __name__ == "__main__":
    main()
