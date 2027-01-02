"""Feed TV-0057 vectors to cooked pawn/Matinee functions on linked W2 objects."""
import json
import os
from pathlib import Path
import subprocess
import sys


def wire(case):
    i, e = case["input"], case["expected"]
    if case["group"] == "spin_query":
        return ["spin", i["current_move"], i["previous_move"], i["shield_blocking"],
                i["can_deflect"], e["is_doing_deflect_spinning"]]
    if case["group"] == "native_skip_query":
        return ["skip", i["cinematic_mode"], len(i["iteration_order"]), i["initial_out"] or "-", e[0], e[1] or "-",
                *(v for mat in i["iteration_order"]
                  for v in (mat["id"], mat["playing"], mat["skippable"], mat["show_ui"]))]
    if case["group"] == "pad_basing":
        return ["pad", i["active"], i["touch_latch"], i["placement_context_still_running"],
                "AlicePawn" in i["based"], "AliceClonePawn.Live" in i["based"],
                "AliceClonePawn.Dying" in i["based"], bool(i["overlap_only"]), e[0], e[1],
                bool(e[2])]
    if case["group"] == "pad_translation":
        assert i["mirror_mesh_found"]
        return ["pad-tick", i["active"], i["old_scalar"], i["event_latched"], i["delta"], i["distance"],
                i["move_time"], e[0], e[1], "StopMoveSound" in e[2], "SeqEvent_PadActivated" in e[2],
                "SeqEvent_PadDeactivated" in e[2]]
    return None


if __name__ == "__main__":
    if not os.getenv("AMR_W2_MECHANICS_COLLISION"):
        sys.exit(77)
    data = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    assert data["id"] == "TV-0057"
    rows = []
    for case in data["cases"]:
        fields = wire(case)
        if fields is not None:
            rows.append([fields[0], case["id"], *fields[1:]])
    assert len(rows) == 24
    tape = "\n".join(" ".join(str(int(v)) if isinstance(v, bool) else str(v) for v in row) for row in rows) + "\n"
    result = subprocess.run([sys.argv[1], "mechanics-vectors", sys.argv[3]], input=tape, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(result.stdout, end="")
    result.check_returncode()
    assert [line for line in result.stdout.splitlines() if line.startswith("TV-0057 ")] == [
        f"TV-0057 {row[1]} PASS" for row in rows]
