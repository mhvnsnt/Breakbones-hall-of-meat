#!/usr/bin/env python3
"""Replay W1 via the controller and UI on a host. Never connects to a device."""
import argparse
import csv
import json
import math
from pathlib import Path
import re
import subprocess


CROSS, SQUARE, LEFT = 1, 2, 16  # LivePadButton, not platform masks
ROUTES = {"wait": 2220, "encounter": 3180, "clear": 6240, "gate": 6570}
RECORDING = Path(__file__).resolve().parents[2] / "tests/replays/w1-pad-clear.tsv"


def recorded_pad():
    # Run-length encoded display samples, neutral right stick. No targeting
    # logic or feedback from the replay is needed to reproduce this route.
    remaining = ROUTES["clear"]
    with RECORDING.open(encoding="ascii", newline="") as stream:
        rows = csv.DictReader(stream, delimiter="\t")
        require(rows.fieldnames == ["frames", "lx", "ly", "buttons"], "Wrong pad header")
        for row in rows:
            length, x, y, buttons = (int(row[key]) for key in rows.fieldnames)
            require(0 < length <= remaining and 0 <= x <= 255 and 0 <= y <= 255 and
                    not buttons & ~(CROSS | SQUARE | LEFT), "Invalid recorded pad input")
            remaining -= length
            for _ in range(length):
                yield f"{1/30:.10f} {x} {y} 128 128 0 {buttons}\n"
    require(remaining == 0, "Truncated pad recording")


def samples(route):
    # The script format takes display samples. No pose, camera or world writes.
    if route in ("clear", "gate"):
        yield from recorded_pad()
        if route == "gate":
            # Steer right out of the arena, then head down the passage.
            for i in range(ROUTES["gate"] - ROUTES["clear"]):
                yield f"{1/30:.10f} {182 if i < 61 else 128} 0 128 128 0 0\n"
        return
    taps = {800, 820, 1210, 1270, 1280, 1300, 1450, 1500, 1510, 1560, 1610, 1630,
            1770, 1840, 1900, 1920, 2120, 2200, 2400, 2460, 2580}
    for i in range(ROUTES[route]):
        x = y = 128
        buttons = 0
        if 30 <= i < (54 if route == "wait" else 51):
            y = 0
        if route == "encounter":
            if 840 <= i <= 1220:
                x = 60 if i < 865 else 128 if i < 973 else 60 if i < 1062 else 155
                y = 0
            if 1660 <= i <= 2130 or 2520 <= i <= 2730:
                y = 0
            if i in taps:
                buttons |= CROSS
            if (1500 <= i < 1584 or 2450 <= i < 3050) and i % 10 < 7:
                buttons |= LEFT
            if (1550 <= i <= 1890 or 2510 < i < 3170) and i % 16 < 5:
                buttons |= SQUARE
        yield f"{1/30:.10f} {x} {y} 128 128 0 {buttons}\n"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def wait_camera(log):
    def xy(pattern):
        return {int(i): (float(x), float(y)) for i, x, y in re.findall(pattern, log, re.M)}

    player = xy(r"^pose frame (\d+) .*? loc \(([-.\d]+), ([-.\d]+),")
    camera = xy(r"^pad f(\d+) .*? camera \(([-.\d]+) ([-.\d]+) ")
    frames = range(810, 2101, 30)
    require(all(i in player and i in camera for i in frames), "Missing stationary camera samples")
    gap = min(math.dist(player[i], camera[i]) for i in frames)
    require(gap > 120, f"Camera pushed into Alice while stationary ({gap:.2f} uu)")
    return {"samples": len(frames), "min_xy_uu": round(gap, 3)}


def check_clear(log):
    hits = re.findall(r"^ *f(\d+) melee \S+ TakeDamage \S+\.AlicePawn_\d+ -> "
                      r"\S+\.AliceGameDoomGeneralPawn_(\d+) damage=4 health=(\d+) -> (-?\d+)$",
                      log, re.M)
    deaths = [int(f) for f, _, _, after in hits if int(after) <= 0]
    require(len(hits) == 21 and deaths == [3298, 5445, 5912], "Unexpected W1 damage trace")
    require(len({actor for _, actor, _, _ in hits}) == 3, "Missing combat pawn")
    for actor in {actor for _, actor, _, _ in hits}:
        hp = [(int(before), int(after)) for _, who, before, after in hits if who == actor]
        require(hp == [(n, n - 4) for n in range(25, 0, -4)], "Broken damage sequence")
    events = re.findall(r"^ *f(\d+) event Engine\.SeqEvent_Death \S+ \[W_DoomGrunt_", log, re.M)
    require(list(map(int, events)) == deaths, "Missing scripted deaths")
    require(re.search(r"^ *f5975 event Engine\.SeqEvent_RemoteEvent \S+ \[CombatGating\]", log, re.M)
            and re.search(r"^ *f6219 out Engine\.SeqAct_Destroy \S+ \[CombatGating\]", log, re.M)
            and "combat frame f6239 camera=1 bound=0 drawn=0 live=0 " in log,
            "Encounter did not release its gate")
    return {"hits": len(hits), "deaths": deaths, "gate": 6219}


def check_gate(log):
    """Both the gameplay and scenery packages must be loaded and shown."""
    events = re.findall(r"^stream f(\d+) Chapter1_W1_VoT_06(_S)? loaded (\d) visible (\d) ", log, re.M)
    require(events == [(frame, suffix, "1", visible)
                       for frame, visible in (("6375", "0"), ("6376", "1"))
                       for suffix in ("", "_S")], "Missing or late W1 gate transition")
    require("pawn bit hash rows 6570 digest 8e02b389c3f908e1\n" in log and
            re.search(r"^streaming .* 14 loaded, 0 failed; .* 33 events,", log, re.M),
            "Incomplete route beyond the first fight")


def verify(route, log):
    match = re.search(r"^pawn bit hash rows (\d+) digest ([0-9a-f]+)$", log, re.M)
    require(match and int(match[1]) == ROUTES[route], "Incomplete gameplay trace")
    require("script error groups 0\n" in log, "Script errors")
    result = {"samples": int(match[1]), "digest": match[2]}
    for role, begin, end in (("Alice", 47, 785), ("Cat", 93, 734)):
        poses = re.findall(rf"^meeting {role} f(\d+) .* hash=([0-9a-f]+)$", log, re.M)
        require([int(i) for i, _ in poses] == list(range(begin, end + 1)) and
                len({pose for _, pose in poses}) >= 500, f"Missing, repeated or frozen {role}")
        result[role] = len(poses)
    require("stream f1085 Chapter1_W1_Cin_121b loaded 0 visible 0 " in log and
            "stream f1087 Chapter1_W1_Cin_121b loaded 1 visible 1 " in log,
            "Meeting level did not unload and return")
    voices = re.findall(r"^audio f(\d+) start cue=Chapter1_W1_Cin_121b\.\S+ wave=VO_", log, re.M)
    require(voices == ["123", "467", "543"], "Unexpected voiced cue starts")
    require(re.search(r"^audio cues .* errors 0;", log, re.M), "Audio errors")
    if route == "wait":
        result["camera"] = wait_camera(log)
    else:
        weapons = re.findall(r"^combat frame f(\d+) .* weapon=1 .* attached=knife", log, re.M)
        visible = re.findall(r"^combat frame f(\d+) .* drawn=[1-9]\d* live=[1-9]", log, re.M)
        require(weapons and weapons[0] == "1552", "Missing first blade attachment")
        require(visible and visible[0] == "1962" and len(visible) >= 300,
                "First encounter never became visible or ended early")
        result.update(blade=int(weapons[0]), first_visible=int(visible[0]), visible=len(visible))
        if route in ("clear", "gate"):
            result.update(check_clear(log))
        if route == "clear":
            require(result["digest"] == "40a9025557301128", "Player path changed during combat")
        elif route == "gate":
            check_gate(log)
            result["next_visible"] = 6376
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--amr", required=True, type=Path, help="Staged W1 game data")
    parser.add_argument("--out", required=True, type=Path, help="New directory for scripts and traces")
    parser.add_argument("--through-gate", action="store_true", help="also check the extended W1 pack")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=False)
    stage = args.amr
    results = {}
    for route in ROUTES:
        if route == "gate" and not args.through_gate:
            continue
        pad, log = args.out / (route + ".pad"), args.out / (route + ".log")
        pad.write_text("".join(samples(route)), encoding="ascii")
        cmd = [args.build / "amr_world", stage / "packages", "--coalesced", stage / "Coalesced_INT.bin",
               "--level-collision-cache", stage / "collision/levels", "--level-collision", "2",
               "--release-packages", "--pawn-bit-hash", "--root-profile", "--level", "Chapter1_W1_P",
               "--start", "w1_blade_approach", "--dt", "1/30", "--collision-source", "cooked_flags",
               "--pad-script", pad, "--pad-ui", "--every", "30", "--meeting-visual", stage,
               "--combat-visual", stage / "vita-npc", "--audio-trace"]
        if route in ("clear", "gate"):
            cmd.extend(["--kismet-trace-from", "2290"])
        with log.open("wb") as stream:
            subprocess.run(cmd, check=True, stdout=stream, stderr=subprocess.STDOUT)
        results[route] = verify(route, log.read_text(encoding="utf-8", errors="replace"))
    report = json.dumps(results, indent=2)
    (args.out / "summary.json").write_text(report + "\n", encoding="utf-8")
    print(report)


if __name__ == "__main__":
    main()
