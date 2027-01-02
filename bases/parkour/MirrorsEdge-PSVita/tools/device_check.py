#!/usr/bin/env python3
"""Judge what the screen showed and what the mixer played around the events of a run.

    python tools/device_check.py EXPECTED --side console RUN...    RUN: a run folder with boot.log
    python tools/device_check.py EXPECTED --side host LOG...       LOG: the file of ME_DEVICE_RECORD

The lines come from src/automation/device_record.h. EXPECTED is written before the run, with the columns id, side,
kind, chapter, trigger, branch, window, expected. Four kinds are judged here:

    cover   window 0-1.4, expected ffffff>=0.94: within these seconds after the trigger a frame is this colour on
            nine points of ten, to 0.94, and the last frame of the window is not
    voice   window 0-60, expected TdBot>=50: a voice of a speaker whose name holds TdBot, with this energy
    nomat   no presented frame has a draw without its material or its image
    effects expected sprites or meshes: between two checkpoints where five frames of the record or more have such an
            emitter in view, at least one of these frames draws one

A trigger is an event (restart), an event and its object (matinee_seek:Package.Object, checkpoint:Name), or
start:Name for the first frame of a scene that begins at this checkpoint. A trigger that no run of its chapter met is
red. A chapter that nobody played is grey. On the console a cover is judged on the pixels of the
presented frames only. A host has none: there it is the quad that the renderer is given, and a host cell never says
that the console drew it.

Exit code 0 green, 1 red with a reason code on each line, 2 for an input that cannot be read. GREY lines are cells of
the list that this side cannot judge.
"""
import argparse
import csv
import re
import sys
from pathlib import Path

POINTS = 144
SHARE = 0.9  # of the points: text of the HUD may cross a few of them
EDGE = 1.2  # seconds: outside the windows of the events the record holds one frame in thirty
KINDS = ("cover", "voice", "nomat", "effects")
EFFECTS = {"sprites": "fx", "meshes": "fxmesh"}
SEEN = 5  # frames of the record, one in thirty
FIELD = re.compile(r"(\w+)=(\S+)")


class Bad(ValueError):
    pass


def read(path):
    """The scenes of one run: [dict(chapter, start, events=[(frame, event, id)], frames, voices=[(frame, cue, speaker, energy)])]."""
    path = Path(path)
    log = path / "boot.log" if path.is_dir() else path
    scenes, lost, seen = [], 0, False
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith(("device ", "voice ")) or line.startswith("device record:"):
            continue
        f = dict(FIELD.findall(line))
        try:
            if "part" in f:
                number = int(f["part"])
                while len(scenes) < number:
                    scenes.append(dict(chapter="-", start="-", events=[], frames=[], voices=[]))
                scene, seen = scenes[number - 1], True
                scene.update(chapter=f["chapter"], start=f["from"])
            elif "lost" in f:
                lost += int(f["lost"])
            elif not seen:
                raise Bad(f"{log}: a line before its scene: {line[:80]}")
            elif line.startswith("voice "):
                scene["voices"].append((int(f["f"]), f["cue"], f["speaker"], float(f["energy"])))
            elif f["ev"] != "-":
                scene["events"].append((int(f["f"]), f["ev"], f["id"]))
            else:
                scene["frames"].append(dict(ms=int(f["ms"]), frame=int(f["f"]), quad=f["quad"], grid=f["grid"],
                                            nomat=int(f["nomat"]), fx=f.get("fx"), fxmesh=f.get("fxmesh")))
        except KeyError as e:
            raise Bad(f"{log}: no {e} in: {line[:80]}") from e
    if not scenes:
        raise Bad(f"{log}: no device record")
    if lost:
        raise Bad(f"{log}: {lost} rows of the record were lost")
    for scene in scenes:
        scene["frames"].sort(key=lambda r: r["frame"])
        scene["events"].sort(key=lambda r: r[0])
    return scenes


def distance(point, colour):
    return max(abs(a - b) for a, b in zip(point, colour))


def cover(row, colour, side):
    """How much of `colour` the frame shows on nine points of ten, 0 to 1. None without a picture."""
    if side == "host":
        if row["quad"] == "-":
            return 0.0
        r, g, b, a = map(float, row["quad"].split(","))
        # The material of the fade moves the farthest colour by the cube of the amount.
        return a ** 3 if distance((r * 255, g * 255, b * 255), colour) < 3 else 0.0
    if row["grid"] == "-":
        return None
    data = bytes.fromhex(row["grid"])
    if len(data) != 3 * POINTS:
        raise Bad(f"frame {row['frame']}: a grid of {len(data)} bytes")
    near = sorted((1 - distance(data[i:i + 3], colour) / 255 for i in range(0, len(data), 3)), reverse=True)
    return near[int(POINTS * SHARE) - 1]


def triggers(scene, name):
    """The frames of a trigger in a scene."""
    event, _, thing = name.partition(":")
    if event == "start":
        return [scene["frames"][0]["frame"]] if scene["frames"] and thing == scene["start"] else []
    return [frame for frame, ev, got in scene["events"] if ev == event and (not thing or got == thing)]


def window(cell, scene, frame):
    """The frames of the record in the window of a cell, as [(seconds after the trigger, frame)], and its end.

    An event has the time of its tick, and its picture comes later. So count from the first frame shown after it."""
    first, last = (float(x) for x in cell["window"].split("-"))
    rows = [r for r in scene["frames"] if r["frame"] >= frame]
    after = [((r["ms"] - rows[0]["ms"]) / 1000, r) for r in rows]
    return [(t, r) for t, r in after if first <= t <= last], last


def judge_cover(cell, scene, frame, side):
    """(reason code or '', detail) for one occurrence."""
    m = re.fullmatch(r"([0-9a-f]{6})>=([0-9.]+)", cell["expected"])
    if not m:
        raise Bad(f"{cell['id']}: expected {cell['expected']}")
    colour, least = bytes.fromhex(m[1]), float(m[2])
    rows, last = window(cell, scene, frame)
    rows = [(t, r["frame"], cover(r, colour, side)) for t, r in rows]
    rows = [row for row in rows if row[2] is not None]
    if not rows or rows[-1][0] < last - EDGE:
        return "no-pixels" if side == "console" else "no-frames", f"the record stops in the window after frame {frame}"
    full = [t for t, _, c in rows if c >= least]
    best, at = max((c, -n) for _, n, c in rows)
    if not full:
        return "cover-absent", f"frame {frame}: at most {best:.2f} of {m[1]}, at frame {-at}"
    if rows[-1][2] >= least:
        return "cover-stays", f"frame {frame}: still {m[1]} after {last} s"
    return "", f"{m[1]} from {full[0]:.2f} to {full[-1]:.2f} s"


def judge_voice(cell, scene, frame, side):
    m = re.fullmatch(r"(.+)>=([0-9.]+)", cell["expected"])
    if not m:
        raise Bad(f"{cell['id']}: expected {cell['expected']}")
    rows, _ = window(cell, scene, frame)
    if not rows:
        return "no-frames", f"no frame in the window after frame {frame}"
    # Between two frames of the record lie up to 30 frames of the game.
    heard = [v for v in scene["voices"] if rows[0][1]["frame"] <= v[0] <= rows[-1][1]["frame"] + 30
             and m[1].lower() in v[2].lower()]
    loud = [v for v in heard if v[3] >= float(m[2])]
    if loud:
        return "", f"{len(loud)} voices, first {loud[0][1]} at frame {loud[0][0]}"
    return "voice-silent", f"frame {frame}: {len(heard)} voices of {m[1]}, none of energy {m[2]}"


def judge_nomat(cell, runs):
    frames = [(name, r) for name, scenes in runs.items() for s in scenes if s["chapter"] == cell["chapter"]
              for r in s["frames"]]
    bad = [(name, r) for name, r in frames if r["nomat"]]
    if bad:
        name, r = bad[0]
        return "nomat", f"{len(bad)} frames, first {name} frame {r['frame']} with {r['nomat']} draws"
    return ("", f"{len(frames)} frames") if frames else ("no-frames", "no frame in the record")


def judge_effects(cell, runs):
    """(red lines, other lines): each stretch between two checkpoints alone."""
    key = EFFECTS.get(cell["expected"])
    if not key:
        raise Bad(f"{cell['id']}: expected {cell['expected']}")
    red, lines, judged = [], [], 0
    for name, scenes in runs.items():
        for scene in scenes:
            if scene["chapter"] != cell["chapter"]:
                continue
            marks = [(0, scene["start"])] + [(f, thing) for f, ev, thing in scene["events"] if ev == "checkpoint"]
            ends = [f for f, _ in marks[1:]] + [float("inf")]
            for (first, place), end in zip(marks, ends):
                rows = [r[key].split("/") for r in scene["frames"] if r[key] and first <= r["frame"] < end]
                rows = [(drawn, int(due)) for drawn, due in rows if int(due)]
                if len(rows) < SEEN:
                    continue
                judged += 1
                what = f"{cell['id']}: {name}: {place}: {cell['expected']} in view in {len(rows)} frames"
                if any(drawn == "-" for drawn, _ in rows):
                    lines.append(f"GREY {what}, and nothing counts what is drawn")
                elif not sum(int(drawn) for drawn, _ in rows):
                    red.append(f"effects-absent {what}, none drawn")
                else:
                    lines.append(f"ok {what}, {sum(int(drawn) > 0 for drawn, _ in rows)} of them draw some")
    if not judged:
        lines.append(f"GREY {cell['id']}: {cell['expected']} are nowhere in view for {SEEN} frames")
    return red, lines


def check(cells, runs, side):
    """(red lines, other lines) for the cells of this side. runs: {name: scenes}."""
    red, lines = [], []
    for cell in cells:
        if cell["kind"] not in KINDS or cell["side"] != side:
            continue
        if not any(s["chapter"] == cell["chapter"] for scenes in runs.values() for s in scenes):
            lines.append(f"GREY {cell['id']}: no run of {cell['chapter']}")
            continue
        if cell["kind"] == "effects":
            r, more = judge_effects(cell, runs)
            red, lines = red + r, lines + more
            continue
        if cell["kind"] == "nomat":
            if side == "host":
                lines.append(f"GREY {cell['id']}: a host has no renderer")
                continue
            code, detail = judge_nomat(cell, runs)
            (red if code else lines).append(f"{code or 'ok'} {cell['id']}: {detail}")
            continue
        judge, met = judge_cover if cell["kind"] == "cover" else judge_voice, 0
        for name, scenes in runs.items():
            for scene in scenes:
                if scene["chapter"] != cell["chapter"]:
                    continue
                for frame in triggers(scene, cell["trigger"]):
                    met += 1
                    code, detail = judge(cell, scene, frame, side)
                    (red if code else lines).append(f"{code or 'ok'} {cell['id']}: {name}: {detail}")
        if not met:
            red.append(f"cell-not-run {cell['id']}: no run met {cell['trigger']}")
    return red, lines


def cells_of(path):
    text = [line for line in Path(path).read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]
    rows = list(csv.DictReader(text, delimiter="\t"))
    need = {"id", "side", "kind", "chapter", "trigger", "branch", "window", "expected"}
    if not rows or need - set(rows[0]):
        raise Bad(f"{path}: not an expected.tsv")
    return rows


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("expected", type=Path)
    p.add_argument("--side", choices=("console", "host"), required=True)
    p.add_argument("--only", help="ids that hold this text")
    p.add_argument("runs", type=Path, nargs="+")
    a = p.parse_args(argv)
    try:
        cells = [c for c in cells_of(a.expected) if not a.only or a.only in c["id"]]
        cells = [c for c in cells if c["side"] == a.side and c["kind"] in KINDS]
        if not cells:
            raise Bad(f"no cell of the {a.side}")
        red, lines = check(cells, {run.name: read(run) for run in a.runs}, a.side)
    except (OSError, ValueError) as e:
        print(f"input: {e}", file=sys.stderr)
        return 2
    print("\n".join(lines + ["RED " + r for r in red]))
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
