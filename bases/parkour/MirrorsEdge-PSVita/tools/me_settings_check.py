#!/usr/bin/env python3
"""Every line of the option pages, changed with the pad in the real menu and then looked for in the running chapter.

    me_settings_check.py <me_menus_play> <data> <packages> <work folder> [setting...]

Each setting gets a new save folder and three runs of the prologue. The first one reads the effects, changes the line in
the pause, saves with cross and reads again. The second one starts from that save and must read the same. The third one
takes "Restore defaults", saves, and must read what the first one started with; a fourth start must still have it.
The effects are read where the game uses them (me_settings_effects.cpp). Needs the packages of the player: a private test.
"""
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

GAME, SOUND, VIDEO, PAD = "GameSettingsButton", "AudioSettingsButton", "VideoSettingsButton", "GamepadSettingsButton"


def other(a, b):
    return a != b


def more(a, b):
    return a * b > 0 and abs(b) > 1.1 * abs(a)


def above(a, b):
    return b > a


def below(a, b):
    return b < a


def alike(a, b):
    return a * b > 0 and abs(a - b) <= 40


def equal(a, b):
    return a == b


def opposite(a, b):
    return a * b < 0


# name: page, line, buttons, and for each effect what must be true of its value before and after
SETTINGS = {
    "sensitivity": (PAD, "SensitivityLabel", ["right"] * 3, {"pitch": more, "yaw": more}),
    "invert": (PAD, "InvertAxisLabel", ["right"], {"pitch": opposite}),
    "pad_b": (PAD, "ControllerConfLabel", ["right"], {"sticks_swapped": other, "pitch": alike, "yaw": alike, "walk": equal}),
    "pad_c": (PAD, "ControllerConfLabel", ["right"] * 2, {"button_l": other, "button_r": other}),
    "master": (SOUND, "MasterVolumeLabel", ["left"] * 4, {"volume_Master": below}),
    "music": (SOUND, "MusicVolumeLabel", ["left"] * 3, {"volume_Music": below}),
    "voices": (SOUND, "DialogueVolumeLabel", ["left"] * 3, {"volume_VO": below}),
    "brightness": (VIDEO, "BrightnessLabel", ["right"] * 3, {"gamma": above}),
    "contrast": (VIDEO, "ContrastLabel", ["left"] * 3, {"contrast": below}),
    "difficulty": (GAME, "DifficultyLabel", ["right"], {"energy_rate": other, "vision": below}),
    "vision": (GAME, "LOILabel", ["left"], {"vision": other}),
    "reticle_armed": (GAME, "ReticuleLabel", ["left"], {"reticle": below, "reticle_armed": equal}),
    "reticle_off": (GAME, "ReticuleLabel", ["left"] * 2, {"reticle": below, "reticle_armed": below}),
    "subtitles": (GAME, "SubtitlesLabel", ["left"], {"subtitles": other, "subtitles_hud": other}),
    "pad_d": (PAD, "ControllerConfLabel", ["right"] * 3, {"sticks_swapped": other, "button_l": other, "pitch": alike, "yaw": alike, "walk": equal}),
}
FREE = {"yaw", "pitch"}  # measured by a movement: equal within a few units


def walk(program, data, packages, save, steps):
    done = subprocess.run([program, "story", data, str(save), data + "/sp01_z0", packages, "?Game=TdGame.TdSPStoryGame",
                           "playable", "10", *steps], capture_output=True, text=True, timeout=110, stdin=subprocess.DEVNULL)
    (save / "last.txt").write_text(done.stdout + done.stderr, encoding="utf-8")
    sets = [{}]
    for line in done.stdout.splitlines():
        cells = line.split("\t")
        if cells[0] in ("effect", "setting"):
            name = cells[1] if cells[0] == "effect" else "setting " + cells[1]
            if name in sets[-1]:
                sets.append({})
            sets[-1][name] = float(cells[2])
    return sets


def same(a, b):
    return bool(a) and {k for k in a if abs(a[k] - b.get(k, 1e9)) > (40 if k in FREE else 1e-4)} == set()


def differ(a, b):
    return sorted(k for k in a if abs(a[k] - b.get(k, 1e9)) > (40 if k in FREE else 1e-4))


def check(tool, name):
    page, line, buttons, wanted = SETTINGS[name]
    program, data, packages, work = tool
    save = Path(work) / name
    if save.exists():
        shutil.rmtree(save)
    save.mkdir(parents=True)
    there = ["start", "30", "to:OptionsButton", "cross", "45", "to:" + page, "cross", "45"]
    away = ["45", "circle", "30", "circle", "30", "circle", "45", "effects"]
    first = walk(program, data, packages, save, ["effects", *there, "to:" + line, *(b for x in buttons for b in (x, "4")), "cross", *away])
    if len(first) != 2:
        return name, ["the walk did not end: " + str(save / "last.txt")]
    before, after = first
    faults = [f"{k}: {before.get(k)} then {after.get(k)}" for k, rule in wanted.items()
              if k not in before or not rule(before[k], after[k])]
    again = walk(program, data, packages, save, ["effects"])[0]
    if not same(after, again):
        faults.append("lost by a new start: " + ", ".join(differ(after, again)))
    back = walk(program, data, packages, save, [*there, "square", "45", "cross", "45", "cross", *away])[-1]
    if not same(before, back):
        faults.append("not restored: " + ", ".join(differ(before, back)))
    again = walk(program, data, packages, save, ["effects"])[0]
    if not same(before, again):
        faults.append("the restored value is lost by a new start: " + ", ".join(differ(before, again)))
    return name, faults


def main(arguments):
    if len(arguments) < 4:
        print(__doc__)
        return 2
    tool, names = arguments[:4], arguments[4:] or list(SETTINGS)
    bad = 0
    with ThreadPoolExecutor(3) as pool:
        for name, faults in pool.map(lambda n: check(tool, n), names):
            bad += bool(faults)
            print(name, "good" if not faults else "BAD  " + "; ".join(faults), flush=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
