"""Feed TV-0057 native math and admission vectors to the engine implementation."""
import json
from pathlib import Path
import subprocess
import sys


def wire(case):
    i, e = case["input"], case["expected"]
    group = case["group"]
    if group == "shield_angle":
        return ["angle", i["yaw_delta_units"], i["pitch_delta_units"], i["direction_squared"], e]
    if group == "projectile_return_admission":
        return ["lane", i["shield_result"], i["body_result"] == 0,
                i["caster"] == "NpcProjectile" and i["reboundable"] and i["victim_is_alice"]
                and i["spin_query"], i["shooter"] == "alive", e]
    if group == "rebound_result":
        # The rest of the receipt (including unchanged attribution) concerns
        # object mutation and is checked separately by live projectile tests.
        return ["rebound", *i["projectile_location"], *i["rebound_target"], i["ref_speed"],
                i["max_range"], i["always_max_distance"], *e["return_destination"], *e["velocity"],
                *e["acceleration"], e["flight_time"], e["life_span"]]
    if group == "rebound_target_admission":
        return ["admit", bool(i["npc_hit_npc"]), i["target"] in ("original", "other_npc"),
                i["target"] == "original", i["shared_validity_and_tracker"], e]
    if group == "clone_fuse_tick":
        return ["fuse", i["state"], i["countdown"], i["critical"], i["delta"], i["paused"],
                e["state_before_callback"], e["countdown_left"], e["critical_left"], e["calls_detonate"]]
    if group == "raw_damage_selector_after_admission":
        return ["damage", i["target"] == "alice", i["decrease_hp_when_hit_alice"], i["base_damage"],
                i["owner_bonus_fraction"], e]
    if group == "clock_bomb_body_admission":
        return ["blast", i["target"] == "kynapse", i["target"] == "clone", i["clone_weapon_allow_clone_bit"],
                i["shared_validity_and_tracker"], i["body_overlap"], i["shield_contact"], e]
    return None


if __name__ == "__main__":
    data = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    assert data["id"] == "TV-0057" and len(data["cases"]) == 85
    rows = []
    for case in data["cases"]:
        fields = wire(case)
        if fields is not None:
            rows.append([fields[0], case["id"], *fields[1:]])
    assert len(rows) == 39
    tape = "\n".join(" ".join(str(int(v)) if isinstance(v, bool) else str(v) for v in row) for row in rows) + "\n"
    result = subprocess.run([sys.argv[1]], input=tape, text=True, capture_output=True)
    print(result.stdout, end="")
    print(result.stderr, end="", file=sys.stderr)
    result.check_returncode()
    assert result.stdout.splitlines() == [f"TV-0057 {row[1]} PASS" for row in rows]
