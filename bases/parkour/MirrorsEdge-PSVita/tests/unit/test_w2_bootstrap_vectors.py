"""Feed TV-0055 to AMR's cooked console/input and Sphinx bootstrap paths."""

import json
from pathlib import Path
import subprocess
import sys


def wire(case):
    a, e = case["inputs"], case["expected"]
    rule = case["rule"]
    fields = [rule, case["id"]]
    if rule == "console_hp":
        state = ("health", "regen", "regen_wait")
        assert a["commands"] == [s["command"] for s in e["dispatches"]]
        assert a["maximum"] == e["maximum"] and a["persistent_hp"] == e["persistent_hp"]
        current = [a[k] for k in state]
        fields += [a[k] for k in ("health", "maximum", "regen", "regen_wait", "hud", "player", "cheats")]
        fields.append(len(a["commands"]))
        for step in e["dispatches"]:
            actions = step["ordered_actions"]
            hud = any(isinstance(x, list) and x[0] == "UpdateAliceHealth" for x in actions)
            if step["outcome"] == "handled":
                assert step["receiver"] == "AliceCheatManager"
                current = [step[k] for k in state]
                expected = ["write_current_health", "write_health_regen", "clear_regen_wait", "ClientMessage"]
                if hud:
                    expected.append(["UpdateAliceHealth", current[0], e["maximum"]])
                assert actions == expected
            else:
                assert not actions
            fields += [json.dumps(step["command"]), step["outcome"], step.get("receiver", "-"), *current, hud]
        assert current == [e[k] for k in state]
    elif rule == "offline_setup":
        if e["constructed_class"]:
            assert e["constructed_class"] == "AliceCheatManager"
            assert e["outer"] == "this_controller" and e["cdo_bCanHysteria"] is True
        fields += [a["net_mode"], a["game"], a["preexisting"], e["post_begin_play_call"],
                   e["manager_present"], e["constructed_class"] is not None, e["InitCheatManager_called"]]
    elif rule == "input_binding":
        assert not a["earlier_command_consumed_input"]
        assert e["TriggerHysteria_receiver"] in (None, "AlicePawn")
        fields += [a["applied_layout"] or 0, a["key"], a["phase"],
                   e["TriggerHysteria_receiver"] is not None, e["camera_release_command"]]
    elif rule == "sphinx_state":
        def tri(v):
            return -1 if v is None else int(v)

        assert e["root_motion"] in (None, "RMM_Translate")
        fields += [a["initial"], tri(a["base_init_success"]), a["controller_has_cached_entity"],
                   a["compatible_brain"], tri(a["kismet_control"]), a["outstanding_goto"],
                   e["state_after_init"], e["final_state"], e["control_accepted"], e["stop_goto"],
                   e["root_motion"] is not None]
    else:
        raise ValueError(rule)
    return " ".join(str(int(v)) if isinstance(v, bool) else str(v) for v in fields)


if __name__ == "__main__":
    data = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    assert data["id"] == "TV-0055" and data["schema_version"] == 1
    text = "\n".join(map(wire, data["cases"])) + "\n"
    run = subprocess.run([sys.argv[1], "bootstrap-vectors", sys.argv[3]], input=text, text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(run.stdout, end="")
    if run.returncode:
        raise SystemExit(run.returncode)
    assert [s for s in run.stdout.splitlines() if s.startswith("TV-0055 ")] == [
        f"TV-0055 {c['id']} PASS" for c in data["cases"]]
