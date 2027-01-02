#!/usr/bin/env python3
"""Compare how much work a tick does with the parent commit: poses, bones, sweeps, script calls, draws, allocations.

    gate_work.py measure --game games/G.json --build DIR --data DIR --stage DIR --store STORE [--src TREE] [--pack KEY]
    gate_work.py compare --game games/G.json --store STORE [--commit REV] [--parent REV] [--pairs DIR] [--src TREE]
    gate_work.py commit  --game games/G.json --work WORK

`measure` plays each window of games/G.work.tsv twice with the player of a clean tree (ME_ROUTE_WORK, see
tools/me_route_work.h) and keeps the tables in STORE/<commit>. `compare` adds up the first 300 active ticks of each
window, those in which a policeman fights, and compares each window alone. `commit` is the call of tools/gate.py: it
does the same with the store, the pairs and the parent that WORK/work-counts.json names.

The counts are the same in every run, so a rise of one is a rise. Allocations are the exception: a few of them move
between two runs of one program, so they rise from 1 % on. A rise is red until the commit says why in a line
"Speed: ..." and until a pair of the console exists for THIS window, parent, commit, pack and route. A pair is
PAIRS/<window>-<parent>-<commit>.json, twelve digits of each:

    {"window", "parent", "commit", "pack", "route", "flags": {"parent", "commit"},
     "runs": {"parent": [[tick ms of each frame], ...], "commit": [...]},
     "signature": {"by": "pilot" or "owner", "why": "..."}}

with two runs or more on each side and the same frames in all of them. A tick that is more than 0.5 ms slower at the
median or at the ninetieth percentile needs a signature: the pilot signs up to 1 ms, the owner above it. A
count is never turned into a time here. Instructions, where the machine counts them, only raise an ALARM.

Exit code 0 is green, 1 is red with one line per reason, 2 is an input that cannot be read.
"""
import argparse
import csv
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ACTIVE = 300  # ticks
RUNS = 2
LIMIT, PILOT = 0.5, 1.0  # ms
ALARM = 1.02  # instructions of a phase
STATE = ("frame", "checkpoint", "fighters", "actors")  # columns that are not work
# A table without one of these is refused, whatever the parent has.
COUNTERS = ("draws", "script_calls", "native_calls", "script_steps", "allocations", "sights", "overlaps", "rays_any",
            "rays_blocking", "boxes_any", "boxes_blocking", "pose_plans", "pose_chains", "bones", "poses_aim", "poses_pawn",
            "poses_none")
# Not the same in two runs of one program: the share by which their sum may move.
LOOSE = {"allocations": .01}
PHASES = ("tick", "world", "script", "animation", "collision", "kismet")


class Bad(ValueError):
    pass


def git(src, *words):
    done = subprocess.run(["git", "-C", str(src), *words], capture_output=True, text=True, encoding="utf-8")
    if done.returncode:
        raise Bad(f"git {' '.join(words)}: {done.stderr.strip()}")
    return done.stdout.strip()


def text_hash(data):
    return hashlib.sha256(data.replace(b"\r\n", b"\n")).hexdigest()


def windows(game):
    path = Path(game).with_suffix(".work.tsv")
    text = [line for line in path.read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]
    rows = list(csv.DictReader(text, delimiter="\t"))
    if not rows or set(rows[0]) != {"window", "chapter", "route", "from", "seconds"}:
        raise Bad(f"{path}: not a list of windows")
    return rows


def route_of(window, src):
    """The route file with the line that starts it at the checkpoint of the window."""
    return f"window {window['from']} {window['seconds']}\n".encode() + (Path(src) / window["route"]).read_bytes()


# ---------------------------------------------------------------- measure


def measure(game, src, build, data, stage, store, pack):
    if git(src, "status", "--porcelain", "--untracked-files=no"):
        raise Bad(f"{src} has uncommitted changes: the counts would carry the wrong name")
    program = Path(build) / "me_auto_player"
    commit = git(src, "rev-parse", "HEAD")
    out = Path(store) / commit
    out.mkdir(parents=True, exist_ok=True)
    stamp = dict(commit=commit, program=hashlib.sha256(program.read_bytes()).hexdigest(), pack=pack, routes={})
    for w in windows(game):
        route = route_of(w, src)
        stamp["routes"][w["window"]] = text_hash(route)
        for n in range(1, RUNS + 1):
            with tempfile.TemporaryDirectory() as d:
                Path(d, "route").write_bytes(route)
                env = dict(os.environ, ME_ROUTE_SEED="1", ME_ROUTE_WORK="1", ME_SP01_DATA=str(data), ME_FLIGHT_STAGE=str(stage),
                           ME_LEVEL_PACK=str(Path(stage) / "levels.vlp"))  # without it nothing is drawn
                if sys.platform == "darwin":
                    env["ME_ROUTE_COST"] = "1"
                with open(out / f"{w['window']}.{n}.log", "wb") as log:
                    code = subprocess.run([str(program), "--chapter", w["chapter"], str(data), str(stage), f"{d}/route", f"{d}/table"],
                                          env=env, stdout=log, stderr=log).returncode
                for kind in ("work", "cost"):
                    table = Path(d, f"table.{kind}.tsv")
                    if table.is_file():
                        (out / f"{w['window']}.{n}.{kind}.tsv").write_bytes(table.read_bytes())
            print(f"{w['window']} {n}: player exit {code}")
    (out / "stamp.json").write_text(json.dumps(stamp, indent=1), encoding="utf-8")
    return 0


# ---------------------------------------------------------------- compare


def table(path):
    with open(path, encoding="utf-8") as text:
        return list(csv.DictReader(text, delimiter="\t"))


def active(rows):
    """The first active ticks: a policeman has an enemy."""
    return [r for r in rows if int(r["fighters"]) > 0][:ACTIVE]


def totals(rows):
    return {k: sum(int(r[k]) for r in rows) for k in rows[0] if k not in STATE}


def read(folder, window, red):
    """The sum of each counter over the active ticks of a window, or None when it proves nothing."""
    who = folder.name[:12]
    found = [folder / f"{window}.{n}.work.tsv" for n in range(1, RUNS + 1)]
    if not all(p.is_file() for p in found):
        red.append(f"window-missing {window}: {who} was not played {RUNS} times")
        return None
    runs = [table(p) for p in found]
    lacks = [c for c in COUNTERS if any(not r or c not in r[0] or int(r[0][c]) < 0 for r in runs)]
    if lacks:
        red.append(f"counter-missing {window}: {who} has no {', '.join(lacks)}")
        return None
    runs = [active(r) for r in runs]
    if min(map(len, runs)) < ACTIVE:
        red.append(f"fight-missing {window}: {who} has {min(map(len, runs))} active ticks of {ACTIVE}")
        return None
    exact = [[{k: v for k, v in tick.items() if k not in LOOSE} for tick in r] for r in runs]
    if any(r != exact[0] for r in exact):
        at = next(a["frame"] for a, b in zip(exact[0], exact[1]) if a != b)
        red.append(f"not-repeatable {window}: two runs of {who} differ from frame {at}")
        return None
    sums = [totals(r) for r in runs]
    for counter, share in LOOSE.items():
        few, many = min(s[counter] for s in sums), max(s[counter] for s in sums)
        if many > few * (1 + share):
            red.append(f"not-repeatable {window}: {who} has {few} and {many} {counter}")
            return None
    return sums[0]


def percentile(values, part):
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * part))]


def judge_pair(path, window, parent, commit, pack, route):
    """(reason or '', line) of the pair of a window."""
    if not path.is_file():
        return "pair-missing", f"no {path.name}"
    pair = json.loads(path.read_text(encoding="utf-8"))
    for key, want in (("window", window), ("parent", parent), ("commit", commit), ("pack", pack), ("route", route)):
        if pair.get(key) != want:
            return "pair-of-another", f"{path.name}: its {key} is {str(pair.get(key))[:12]}, not {str(want)[:12]}"
    flags, runs = pair.get("flags", {}), pair.get("runs", {})
    if "parent" not in flags or flags.get("parent") != flags.get("commit"):
        return "pair-of-another", f"{path.name}: the two sides do not have the same flags"
    sides = [runs.get("parent", []), runs.get("commit", [])]
    if min(map(len, sides)) < 2:
        return "pair-short", f"{path.name}: two runs on each side"
    frames = {len(r) for side in sides for r in side}
    if len(frames) != 1 or min(frames) < ACTIVE:
        return "pair-short", f"{path.name}: {sorted(frames)} frames, the same number is needed in all runs, {ACTIVE} or more"
    # Frame by frame: the faster run of each side, so that a stall of the console counts for neither.
    old, new = ([min(ms) for ms in zip(*side)] for side in sides)
    worse = {name: percentile(new, part) - percentile(old, part) for name, part in (("median", .5), ("p90", .9))}
    line = f"tick median {worse['median']:+.2f} ms, p90 {worse['p90']:+.2f} ms on the console"
    most = max(worse.values())
    if most <= LIMIT:
        return "", line
    signed = pair.get("signature") or {}
    if signed.get("why", "").strip() and (signed.get("by") == "owner" or (signed.get("by") == "pilot" and most <= PILOT)):
        return "", f"{line}, signed by the {signed['by']}: {signed['why']}"
    return "pair-slow", f"{line}, {'the owner' if most > PILOT else 'the pilot'} has not signed it"


def alarms(old, new, window):
    paths = [folder / f"{window}.1.{kind}.tsv" for folder in (old, new) for kind in ("cost", "work")]
    if not all(p.is_file() for p in paths):
        return [f"GREY {window}: no instruction counts on this machine"]
    sums = []
    for cost, work in (paths[:2], paths[2:]):
        frames = {r["frame"] for r in active(table(work))}
        rows = [r for r in table(cost) if r["frame"] in frames]
        sums.append({p: sum(int(r[p]) for r in rows) for p in PHASES})
    return [f"ALARM {window}: instructions of {p} x{sums[1][p] / sums[0][p]:.3f}" for p in PHASES
            if sums[0][p] and sums[1][p] > ALARM * sums[0][p]]


def claims(src, parent, commit):
    """Register entries of this range that claim a gain on the console without the pair that shows it."""
    red = []
    for name in git(src, "diff", "--name-only", "--diff-filter=AM", parent, commit, "--", "docs/engine").splitlines():
        if name.endswith("README.md"):
            continue
        new = git(src, "show", f"{commit}:{name}")
        try:
            old = git(src, "show", f"{parent}:{name}")
        except Bad:
            old = ""
        measured = re.compile(r"^status: vita-measured$", re.M)
        if measured.search(new) and not measured.search(old) and not re.search(r"\bpair: \S+\.json\b", new):
            red.append(f"gain-without-pair {Path(name).stem}: it says vita-measured and names no \"pair: FILE.json\"")
    return red


def compare(game, src, store, commit, parent, pairs):
    commit = git(src, "rev-parse", commit)
    parent = git(src, "rev-parse", parent or commit + "^")
    old, new = Path(store) / parent, Path(store) / commit
    red, lines = claims(src, parent, commit), []
    for folder in (old, new):
        if not (folder / "stamp.json").is_file():
            red.append(f"not-measured {folder.name[:12]}: run gate_work.py measure on it")
    if len(red) and any(r.startswith("not-measured") for r in red):
        return red, lines
    stamps = [json.loads((f / "stamp.json").read_text(encoding="utf-8")) for f in (old, new)]
    if stamps[0]["pack"] != stamps[1]["pack"]:
        return red + [f"pack-differs: {stamps[0]['pack']} and {stamps[1]['pack']}"], lines
    said = re.findall(r"^Speed: \S.*", git(src, "log", "--format=%B", f"{parent}..{commit}"), re.M)
    for w in windows(game):
        name = w["window"]
        routes = [s["routes"].get(name) for s in stamps]
        if routes[0] != routes[1]:
            red.append(f"route-differs {name}: the parent was not played with this route, measure it again")
            continue
        a, b = read(old, name, red), read(new, name, red)
        if a is None or b is None:
            continue
        gone = sorted(set(a) - set(b))
        if gone:
            red.append(f"counter-missing {name}: the parent counts {', '.join(gone)}")
            continue
        lines += alarms(old, new, name)
        rises = {k: (a.get(k, 0), v) for k, v in b.items() if v > a.get(k, 0) * (1 + LOOSE.get(k, 0))}
        if not rises:
            lines.append(f"ok {name}: no counter rises")
            continue
        text = ", ".join(f"{k} {x / ACTIVE:.2f} -> {y / ACTIVE:.2f}" for k, (x, y) in sorted(rises.items()))
        if not said:
            red.append(f"rise-undeclared {name}: per tick {text}")
        reason, line = judge_pair(Path(pairs) / f"{name}-{parent[:12]}-{commit[:12]}.json", name, parent, commit,
                                  stamps[1]["pack"], routes[1])
        if reason:
            red.append(f"{reason} {name}: {line}" + ("" if not said else f"; per tick {text}"))
        else:
            lines.append(f"ok {name}: {text}; {line}")
    return red, lines


def show(red, lines):
    print("\n".join(lines + ["RED " + r for r in red]))
    return 1 if red else 0


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    m, c, g = (sub.add_parser(x) for x in ("measure", "compare", "commit"))
    for q in (m, c, g):
        q.add_argument("--game", type=Path, required=True)
    for q in (m, c):
        q.add_argument("--store", type=Path, required=True)
        q.add_argument("--src", type=Path, default=Path(__file__).resolve().parents[1])
    for name in ("build", "data", "stage"):
        m.add_argument("--" + name, type=Path, required=True)
    m.add_argument("--pack", default="-", help="the key of the cooked data")
    c.add_argument("--commit", default="HEAD")
    c.add_argument("--parent")
    c.add_argument("--pairs", type=Path)
    g.add_argument("--work", type=Path, required=True)
    a = p.parse_args(argv)
    try:
        if a.what == "measure":
            return measure(a.game, a.src, a.build, a.data, a.stage, a.store, a.pack)
        if a.what == "compare":
            return show(*compare(a.game, a.src, a.store, a.commit, a.parent, a.pairs or a.store / "pairs"))
        path = a.work / "work-counts.json"
        if not path.is_file():
            print(f"GREY work counts: no {path}, so nothing was compared")
            return 0
        config = json.loads(path.read_text(encoding="utf-8"))
        store = Path(config["store"]).expanduser()
        return show(*compare(a.game, a.work / "src", store, config.get("commit", "HEAD"), config.get("parent"),
                             Path(config.get("pairs", store / "pairs")).expanduser()))
    except (OSError, ValueError, KeyError) as e:
        print(f"input: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
