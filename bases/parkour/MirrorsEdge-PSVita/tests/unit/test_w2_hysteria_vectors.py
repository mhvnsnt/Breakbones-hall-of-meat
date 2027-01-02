"""Feed the owner's TV-0030 Hysteria vectors to the cooked VM and native fixture."""
import json
import os
from pathlib import Path
import subprocess
import sys

STATE = ("active", "playing", "pending", "ever", "retrigger", "matched", "deferred")


def wire(case):
    i, e, case_id = case["inputs"], case["expected"], case["id"]
    rule = case["rule"]
    if rule == "script_press":
        assert e["phase_change"] is None
        return ["press", case_id, i["health"], i["active"], i["anytime"], i["prior_pending"], e["pending"]]
    if rule == "script_tick":
        events = [f"{v[0]}:{v[1]}" if isinstance(v, list) else v for v in e["logical_events"]]
        return ["tick", case_id,
                *(i.get(k, default) for k, default in {
                    "health": 8, "permission": True, "enable": True, "anytime": False,
                    "cinematic": False, "cheat_allowed": True, "dead": False, "horse_combo": False,
                    "left": 60.0, "duration": 60.0, "delta": 0.0, "counter": 360,
                }.items()),
                *(i.get(k, False) for k in STATE), *(e[k] for k in STATE),
                e["left"], e["counter"], i.get("trigger_at", 20.0), i.get("reactive", 50.0), *events]
    if rule == "native_radius":
        owned = i["owned_dummy_weapon"]
        data = ["native", case_id, owned, bool(i["initial_pawn_flags"] & 0x80000),
                bool(e["pawn_flags"] & 0x80000), bool(i["initial_weapon_flags"] & 0x400000),
                bool((e["weapon_flags"] or i["initial_weapon_flags"]) & 0x400000)]
        if owned:
            assert e["ordered_calls"] == ["TriggerRadiusDamageLight", "RadiusArmActorTrackerAndSurfaceEffect",
                                          "SubmitSlowMotion"]
            data += [e[k] for k in ("socket", "seconds", "radius", "damage_field", "knockback",
                                    "strength_byte", "interval", "max_triggers")]
            data += e["slomo"]
        else:
            assert not e["ordered_calls"]
        return data
    if rule == "authored_clip":
        return ["clip", case_id, i["alicegame_export"],
                *(e[k] for k in ("name", "radial_notify", "radial_at_clip_s", "weapon_class", "socket", "seconds",
                                 "radius", "damage_authored", "knockback", "strength", "hits", "slomo_notify",
                                 "slomo_at_clip_s")), *e["slomo"], e["effect_at_clip_s"], e["effect_attach"]]
    if rule == "cooked_spawn_template":
        rows = e["TriggerAnimSequence"]
        return ["archetype", case_id, i["gameinfo_cdo"], i["cache_index"],
                *(e[k] for k in ("alicegame_export", "bCanHysteria", "bEnableHysteria", "bRecoverHealth",
                                  "HysteriaDuration", "TriggrHealth", "ReactiveHealth")),
                e["HysteriaParticle"] or 0, e["EnterHysteriaParticle"], e["mesh"], len(rows), *rows]
    if rule == "select_entry_clip":
        rows = i["trigger_anim_sequence"]
        draw = i["injected_crt_rand_output"]
        return ["select", case_id, draw if draw is not None else -1, e["draws"],
                e.get("index", -1), e["name"], e.get("radial_notify", 0), e.get("radial_at_clip_s", 0),
                i.get("current_animation_name", "-"), len(rows), *rows]
    if rule == "entry_dispatch":
        assert i["typed_controller"] and i["hysteria_particle"] is None
        calls = e["ordered_calls"]
        if i["can_switch_range_weapon"]:
            move, timer, sound = calls[0][1:], [0.0, False, "-", "self"], 0
            assert calls == [["DoSpecialMove", *move], ["PlayParticle", None]] and not e["timers"]
        else:
            move, timer, sound = [0, False], calls[1][1:], calls[0][1]
            assert calls == [["PlaySound", sound], ["SetTimer", *timer], ["PlayParticle", None]]
            assert e["move_request"] is None
        return ["entry", case_id, i["can_switch_range_weapon"], *move, sound, *timer, e["direct_radius_calls"]]
    if rule == "animation_predicate":
        assert not i["typed_controller"] and i["can_switch_range_weapon"] is None
        return ["predicate", case_id, e["can_play"]]
    if rule == "timer_callback":
        calls = e["ordered_calls"]
        if "current_location" in i:
            assert calls == [["PlayParticle", i["current_location"], i["current_rotation"], *calls[0][3:]],
                             ["TriggerEnterHysteriaRadiusDamage"]]
            return ["particle", case_id, i["callback"], *i["current_location"], *i["current_rotation"],
                    *calls[0][3:], e["direct_radius_calls"]]
        sound, timer = calls[0][1], calls[1][1:]
        assert calls == [["PlaySound", sound], ["SetTimer", *timer]]
        return ["timer", case_id, i["callback"], sound, *timer, e["direct_radius_calls"]]
    if rule == "entry_and_exit_recovery_gate":
        assert not e["entry_recovery_writes"] and not e["exit_recovery_writes"]
        return ["recovery", case_id, i["pawn_health"], i["pawn_health_max"], i["bRecoverHealth"]]
    raise ValueError(f"Unknown vector rule {rule}")


def tape(data):
    return "\n".join(" ".join(str(int(v)) if isinstance(v, bool) else str(v) for v in wire(case))
                     for case in data["cases"]) + "\n"


if __name__ == "__main__":
    if not all(os.getenv(k) for k in ("AMR_W2_PACKAGES", "AMR_W2_COLLISION", "AMR_W2_COALESCED",
                                      "AMR_W2_NATIVE_RETENTION")):
        sys.exit(77)
    data = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    assert data["id"] in ("TV-0030-hysteria", "TV-0030-hysteria-archetype") and data["schema_version"] == 1
    archetype = data["id"].endswith("-archetype")
    lane = "hysteria-archetype-vectors" if archetype else "hysteria-vectors"
    prefix = "TV-0030-archetype " if archetype else "TV-0030 "
    count = 19 if archetype else 31
    expected = [f"{prefix}{case['id']} PASS" for case in data["cases"]]
    assert len(expected) == count
    receipts = []
    for mode in ("retained", "nrm1"):
        run = subprocess.run([sys.argv[1], lane, mode], input=tape(data).encode(),
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(run.stdout.decode(), end="", flush=True)
        if run.returncode == 77:
            sys.exit(77)
        run.check_returncode()
        lines = run.stdout.splitlines()
        assert [s.decode() for s in lines if s.startswith(prefix.encode())] == expected
        assert b"script error groups 0" in lines and b"gameplay package reopens 0" in lines
        receipts.append(b"\n".join(s for s in lines if s.startswith((prefix.encode(), b"  f"))))
        print(f"{data['id']} {mode} {count}/{count} PASS")
    assert receipts[0] == receipts[1], "retained/NRM1 Hysteria receipts differ"
    print(f"{data['id']} retained/NRM1 byte-for-byte parity")
