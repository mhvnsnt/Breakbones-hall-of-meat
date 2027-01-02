"""The night part of the gate that needs a run: fights at a start, and the two ways through a film.

`run` builds the player from a clean tree, plays each scene and film of the game file, and stamps every
output with the commit, the program, the cook and the route. `check` judges a folder of such outputs. An
output without a matching stamp is an old one: its scene is grey ("fixture-only"), never green.
"""
import collections
import concurrent.futures
import csv
import datetime
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

from gates.verdict import Verdict

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "difference_finder"))
import compare  # noqa: E402

HIT_TIME = compare.WAIT  # seconds between a hit on the PC and ours; the PC repeats itself to the frame
FRAMES = 0.1  # seconds: three frames of 30 Hz, which no player can tell apart
BURST = 1.5  # seconds: a round arrives this long after the last row with the clip of firing
AFTER_SKIP = 90  # frames: the film that a skip ends completes within this time
OLD_COLLISION = "invalid or stale"  # what the player prints when its level collision was cooked by another program
MANIFEST = ".manifest.json"


def text_hash(path):
    """The same on every machine: line ends do not count."""
    return hashlib.sha256(Path(path).read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def git(src, *words):
    return subprocess.run(["git", "-C", str(src), *words], capture_output=True, text=True, check=True).stdout.strip()


# ---------------------------------------------------------------- run


def plays(game):
    """[(name, route, checkpoint, chapter, seed)] of everything that a night plays."""
    night = game["night"]
    out = [(name, s["route"], "", s["chapter"], seed) for s in night["scenes"] for seed, name in draws(s)]
    for f in night["films"]:
        out += [(f["name"] + "-" + way, f[way], f["from"], f["chapter"], 1) for way in ("skip", "watch")]
    return out


def draws(s):
    """[(seed, name of the play)] of a scene. A fight depends on chance: `seeds` says how many times it is played."""
    return [(seed, s["name"] + (f".seed{seed}" if seed > 1 else "")) for seed in range(1, s.get("seeds", 1) + 1)]


def run(game, src, build, data, stage, cook, out, jobs=2):
    """Build and play. The stamp says what was played, so the tree must be clean and the build its own."""
    src, build, out = Path(src).resolve(), Path(build).resolve(), Path(out).resolve()
    if git(src, "status", "--porcelain", "--untracked-files=no"):
        raise ValueError(f"{src} has uncommitted changes: the stamp would lie")
    home = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", (build / "CMakeCache.txt").read_text(), re.M)
    if not home or Path(home[1]).resolve() != src:
        raise ValueError(f"{build} does not build {src}")
    subprocess.run(["ninja", "-j", str(jobs), "-C", str(build), "me_auto_player"], check=True, stdout=subprocess.DEVNULL)
    program = build / "me_auto_player"
    stamp = {"commit": git(src, "rev-parse", "HEAD"), "program": hashlib.sha256(program.read_bytes()).hexdigest(), "cook": cook}
    out.mkdir(parents=True, exist_ok=True)

    def one(play):
        name, route, start, chapter, seed = play
        files = {k: out / (name + s) for k, s in (("table", ".tsv"), ("census", ".census.tsv"), ("events", ".events"), ("log", ".log"))}
        for path in (*files.values(), out / (name + ".stamp.json")):
            path.unlink(missing_ok=True)
        env = dict(os.environ, ME_ROUTE_SEED=str(seed), ME_CENSUS=str(files["census"]), ME_ROUTE_EVENTS=str(files["events"]),
                   ME_SP01_DATA=str(data), ME_FLIGHT_STAGE=str(stage))
        began = datetime.datetime.now().isoformat(timespec="seconds")
        with open(files["log"], "wb") as log:
            code = subprocess.run([str(program), "--chapter", chapter, str(data), str(stage), str(src / route), str(files["table"])]
                                  + ([start] if start else []), env=env, stdout=log, stderr=log).returncode
        row = dict(stamp, route=text_hash(src / route), began=began, exit=code)
        (out / (name + ".stamp.json")).write_text(json.dumps(row, indent=1), encoding="utf-8")
        return name, code

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(one, plays(game)))


# ---------------------------------------------------------------- judge


def stale(folder, name, route, commit, cook, src):
    """Why the output of a play is not one of this candidate, or an empty string."""
    path = folder / (name + ".stamp.json")
    if not path.is_file():
        return "no stamp"
    stamp = json.loads(path.read_text(encoding="utf-8"))
    for key, want in (("commit", commit), ("cook", cook), ("route", text_hash(Path(src) / route))):
        if stamp.get(key) != want:
            return f"{key} {str(stamp.get(key))[:12]}, not {want[:12]}"
    log = folder / (name + ".log")
    if log.is_file() and OLD_COLLISION in log.read_text(encoding="utf-8", errors="replace"):
        return "the player found its cooked collision invalid or stale"
    return ""


def fires(tracks, cls):
    """Rows in which an actor of the class plays a clip of firing."""
    return sum(n for t in tracks.values() if t.cls == cls for clip, n in t.clips.items() if "fire" in clip.lower())


def rounds(path, end):
    """{class: rounds fired} of our table until `end` seconds, or None when the table counts none (tools/me_census.h)."""
    out, zero, now = None, None, 0.
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            f = line.split("\t")
            if f[0] == "T":
                now = float(f[3])
                zero = now if zero is None else zero
                if now - zero > end:
                    break
            elif f[0] == "S":
                out = collections.Counter() if out is None else out
                out[f[2]] += int(f[4])
    return out


def begin(path):
    with open(path, encoding="utf-8", errors="replace") as file:
        return next((float(line.split("\t")[3]) for line in file if line.startswith("T\t")), 0.)


def align(ours, pc, out):
    """Our table from the game time at which the PC's begins: before it, new actors stand at their place of birth."""
    start, on = begin(pc), False
    with open(ours, encoding="utf-8", errors="replace") as f, open(out, "w", encoding="utf-8", newline="\n") as g:
        for line in f:
            on = on or (line.startswith("T\t") and float(line.split("\t")[3]) >= start)
            if on or line.startswith("S\t0\t-"):
                g.write(line)
    return out


Hit = collections.namedtuple("Hit", "time loss health by")  # by: {(class, name)} of who may have fired


def pc_hits(census):
    """The hits that the player takes on the PC, or None without the table of the player. The PC does not say who
    fired: `by` holds the pawns that played a clip of firing just before."""
    path = census.with_name(census.name.removesuffix(".census.tsv") + ".csv")
    if not path.is_file():
        return None
    first, now, firing = None, 0., []
    with open(census, encoding="utf-8", errors="replace") as file:
        for line in file:
            f = line.rstrip("\n").split("\t")
            if f[0] == "T":
                now = float(f[3])
                first = first or (int(f[2]), now)
            elif f[0] == "A" and len(f) == 20 and "Pawn" in f[3] and "fire" in f[17].lower():
                firing.append((now, (f[3], f[4])))
    out, health = [], None
    with open(path, encoding="utf-8", newline="") as file:
        for row in csv.DictReader(file):
            left = int(float(row["health"]))
            if health is not None and left < health:
                at = first[1] + (int(row["frame"]) - first[0]) * float(row["dt"])
                out.append(Hit(at, health - left, left, {who for t, who in firing if at - BURST <= t <= at}))
            health = left
    return out


def our_hits(census):
    """The hits of the table of tools/me_census.h, or None when it does not write them."""
    out, health = None, None
    with open(census, encoding="utf-8", errors="replace") as file:
        for line in file:
            f = line.rstrip("\n").split("\t")
            if f[0] == "H":
                out, left = out or [], int(f[3])
                if health is not None and left < health:
                    out.append(Hit(float(f[2]), health - left, left, {(f[4], f[5])}))
                health = left
    return out


def death(hits):
    return next((h for h in hits or () if h.health <= 0), None)


def damage(theirs, ours):
    """[(code, class, detail)] for the hits that only this class can have made on the PC."""
    out = []
    for cls in sorted({who[0] for h in ours for who in h.by}):
        there, here = ({h.loss for h in hits if {c for c, _ in h.by} == {cls}} for hits in (theirs, ours))
        if there and there != here:
            out.append(("scene-damage", cls, f"health lost by a hit: PC {sorted(there)}, ours {sorted(here)}"))
    return out


def spread(theirs, ours):
    """Why two lists of times (inf: never) are not of one kind, or an empty string: the median of one lies outside the
    other. A single recording of the PC is its own median, and too few to judge ours by."""
    outside = lambda some, all_: not min(all_) - FRAMES <= statistics.median_low(some) <= max(all_) + FRAMES  # noqa: E731
    if outside(theirs, ours) or len(theirs) >= 3 and outside(ours, theirs):
        say = lambda all_: " ".join("never" if math.isinf(x) else f"{x:.1f}" for x in sorted(all_))  # noqa: E731
        return f"seconds: PC {say(theirs)}, ours {say(ours)}"
    return ""


def judge_draws(theirs, ours):
    """judge_hits for a fight that was played with several seeds: two lists of tables of hits."""
    out = []
    for code, pick in (("scene-first-hit", lambda hits: hits[0] if hits else None), ("scene-death", death)):
        times = [[h.time if h else math.inf for h in map(pick, side)] for side in (theirs, ours)]
        why = spread(*times)
        if why:
            out.append((code, "player", why))
    out += damage(sum(theirs, []), sum(ours, []))
    there, here = ({cls for h in map(death, side) if h for cls, _ in h.by} for side in (theirs, ours))
    if there and here and not there & here:
        out.append(("scene-shooter", "player", f"PC {' or '.join(sorted(there))}, ours {' or '.join(sorted(here))}"))
    return out


def judge_hits(theirs, ours):
    """[(code, item, detail)]: the first hit, the damage of one, the death, and who made it."""
    out = []
    a, b = (h[0] if h else None for h in (theirs, ours))
    when = lambda h, no: f"at {h.time:.1f} s" if h else no  # noqa: E731
    apart = lambda x, y: bool(x) != bool(y) or bool(x) and abs(x.time - y.time) > HIT_TIME  # noqa: E731
    if apart(a, b):
        out.append(("scene-first-hit", "player", f"PC {when(a, 'never')}, ours {when(b, 'never')}"))
    out += damage(theirs, ours)
    a, b = death(theirs), death(ours)
    if apart(a, b):
        out.append(("scene-death", "player", f"PC {when(a, 'lives')}, ours {when(b, 'lives')}"))
    if a and b and a.by:  # by class: the number in the name of a spawned pawn is not the PC's
        there, here = ({cls for cls, _ in h.by} for h in (a, b))
        if not here <= there:
            out.append(("scene-shooter", "player", f"PC {' or '.join(sorted(there))}, ours {' '.join(here)}"))
    return out


def scene(s, pc_files, ours, more=()):
    """[(code, item, detail)] and the reason why the scene was not seen, if any. `more`: our tables with other seeds."""
    with tempfile.TemporaryDirectory() as folder:
        return judge_scene(s, pc_files, *(align(p, pc_files[0], Path(folder) / f"{i}.census.tsv") for i, p in enumerate((ours, *more))))


def judge_scene(s, pc_files, ours, *more):
    end = min(compare.length(p) for p in (*pc_files, ours))
    theirs, hits = pc_hits(pc_files[0]), our_hits(ours)
    for table, taken in ((pc_files[0], theirs), *((p, pc_hits(p)) for p in pc_files[1:]), (ours, hits)):  # after a death the fight is another one
        if death(taken):
            end = min(end, death(taken).time - begin(table))
    mine, _, _ = compare.read(ours, end)
    shots, blind = rounds(ours, end), ""
    pc = compare.read(pc_files[0], end)[0]
    both = theirs is not None and hits is not None
    if both and more:
        # A second run of the PC with the same seed repeats the first one: one table for each seed.
        apart = [pc_hits(p) for p in pc_files if p == pc_files[0] or ".seed" in p.name]
        out = judge_draws([h for h in apart if h is not None], [hits, *(our_hits(p) or [] for p in more)])
    else:
        out = judge_hits(theirs, hits) if both else []
    if theirs and hits is None:
        blind = "our table does not count the hits on the player"
    for cls in s["classes"]:
        there = [t for t in pc.values() if t.cls == cls]
        here = [t for t in mine.values() if t.cls == cls]
        if not there:
            return out, f"the PC table has no {cls}"
        if not here:
            return out, f"{cls} never came"
        seen = end - min(t.first for t in here)
        if seen < s["seconds"]:
            return out, f"{cls} watched for {seen:.1f} s, {s['seconds']} needed"
        if len(here) < len(there):
            out.append(("scene-fewer", cls, f"PC {len(there)}, ours {len(here)}"))
        if fires(pc, cls):
            if shots is None:
                blind = blind or f"our table does not count the rounds of {cls}"
            elif not shots[cls]:
                out.append(("scene-never-fires", cls, f"PC fires in {fires(pc, cls)} rows, ours fired 0 rounds"))
    for r in compare.compare(pc_files, ours, until=end):
        if r["cls"] in s["classes"] and r["question"] in s["questions"]:
            out.append(("scene-" + r["question"], r["name"], f"PC {r['pc']}, ours {r['ours']}"))
    return out, blind


def check_scenes(game, folder, pc, commit, cook, src):
    v = Verdict()
    for s in game["night"]["scenes"]:
        name, ours = s["name"], folder / (s["name"] + ".census.tsv")
        others = [n for seed, n in draws(s) if seed > 1]
        more = [p for p in (folder / (n + ".census.tsv") for n in others) if p.is_file()]
        runs = [p for p in (pc / f"{s['pc']}.census.tsv", *(q for w in ("run", "seed") for q in sorted(pc.glob(f"{s['pc']}.{w}*.census.tsv")))) if p.is_file()]
        why = "no table of the PC" if not runs else "no table" if not ours.is_file() else stale(folder, name, s["route"], commit, cook, src)
        why = why or next((f"{n}: {w}" for n in others for w in [stale(folder, n, s["route"], commit, cook, src)] if w), "")
        if runs and ours.is_file():
            found, unseen = scene(s, runs, ours, more)
            why = why or unseen
            for code, item, detail in found:  # an old table still shows red what it holds
                v.red(code, f"{name}/{item}", detail + (f" (old table: {why})" if why else ""))
            if not why and not found:
                refused = refusal(runs[0])
                if refused:
                    v.grey("pc-refused", name, f"equal to a PC recording that is refused: {refused}")
                else:
                    v.green("scene")
        if why:
            v.grey("fixture-only", name, why)
    return v


def events(path):
    """[(frame, event, id)]. A marker counts whatever its case, spaces and dashes."""
    out = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("device "):
            continue
        f = dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|\s*$)", line))
        if f.get("ev", "-") != "-":
            out.append((int(f["f"]), re.sub(r"[^a-z]", "", f["ev"].lower()), f.get("id", "-")))
    return out


def skipped(rows, film):
    """(code, detail) of a run that must skip `film`; the code is empty when it did."""
    at = {k: [i for i, r in enumerate(rows) if r[1] == k and (k == "skipinput" or r[2] == film)]
          for k in ("skipinput", "matineeseek", "matineecompleted")}
    if not at["skipinput"]:
        return "skip-cell-not-run", "no skip input"
    best = "", ""
    for press in at["skipinput"]:
        inside = lambda k: [i for i in at[k] if i > press and rows[i][0] - rows[press][0] <= AFTER_SKIP]  # noqa: E731
        seek, done = inside("matineeseek"), inside("matineecompleted")
        if not seek:
            best = "skip-without-seek", f"input at frame {rows[press][0]}, no seek of {film} after it"
        elif not any(d > seek[0] for d in done):
            best = "skip-order", f"{film} " + ("completed before its seek" if done else "never completed after its seek")
        else:
            return "", ""
    return best


def watched(rows, film):
    if any(r[1] == "skipinput" for r in rows):
        return "watch-has-input", "the watching run pressed the skip button"
    if any(r[1] == "matineeseek" and r[2] == film for r in rows):
        return "watch-has-seek", f"{film} was moved forward"
    if not any(r[1] == "matineecompleted" and r[2] == film for r in rows):
        return "watch-cell-not-run", f"{film} did not end by itself"
    return "", ""


def check_films(game, folder, commit, cook, src):
    v = Verdict()
    for f in game["night"]["films"]:
        for way, judge, absent in (("skip", skipped, "skip-cell-not-run"), ("watch", watched, "watch-cell-not-run")):
            name = f"{f['name']}-{way}"
            path = folder / (name + ".events")
            why = "no log of events" if not path.is_file() else stale(folder, name, f[way], commit, cook, src)
            if why:
                v.red(absent, name, why)
                if not path.is_file():
                    continue
            rows = events(path)
            code, detail = judge(rows, f["film"])
            if any(r[1] == "tracefull" for r in rows):
                v.red("log-cut", name, "the trace was full")
            if code:
                v.red(code, name, detail)
            elif not why:
                v.green("film-" + way)
    return v


# ---------------------------------------------------------------- recordings of the PC game


def refusal(path):
    """Why a recording of the PC game is refused, or an empty string. tools/pc_oracle/launch.py writes the manifest."""
    path = Path(path)
    name = re.sub(r"\.(census\.tsv|csv|tsv)$", "", path.name)
    manifest = path.with_name(name + MANIFEST)
    if not manifest.is_file():
        return "no manifest"
    try:
        m = json.loads(manifest.read_text(encoding="utf-8"))
        why = []
        if not re.fullmatch(r"[0-9a-f]{64}", str(m.get("movies"))):
            why.append("no hash of the Movies folder")
        if m.get("startup_movies") is not True:
            why.append("films switched off")
        if m.get("sound") is not True:
            why.append("sound off")
        view = m.get("physx_view") or {}
        if m.get("physx") is not True:
            why.append("PhysX off")
        if not view.get("on") or not view.get("off") or view["on"] == view["off"]:
            why.append("no view that the PhysX switch changes")
        if not (isinstance(m.get("hz"), (int, float)) and math.isfinite(m["hz"]) and m["hz"] > 0):
            why.append("no rate")
        if not re.fullmatch(r"[0-9a-f]{64}", str(m.get("exe"))):
            why.append("no hash of the program")
        if (m.get("files") or {}).get(path.name) != hashlib.sha256(path.read_bytes()).hexdigest():
            why.append("the manifest is of another recording")
        return ", ".join(why)
    except (ValueError, AttributeError) as e:
        return f"unreadable manifest: {e}"


def recordings(folder):
    """The tables of the recorder below a folder: each has the log of its launch beside it. The runs in physx/ are the
    proof of the switch itself (record_needed.py), not recordings to compare with."""
    for at, folders, names in os.walk(folder):
        folders[:] = sorted(d for d in folders if d not in ("physx", "game", "backup", "extract", "extract2", "docs-run", "docs-template", "__pycache__"))
        here = set(names)
        for log in sorted(n for n in names if n.endswith(".log")):
            tables = [n for n in (log[:-4] + ".csv", log[:-4] + ".census.tsv") if n in here]
            if tables:
                with open(os.path.join(at, log), "rb") as f:
                    if b"appCmdLine" in f.read(4096):
                        yield from (Path(at) / n for n in tables)


def check_recordings(folders):
    v = Verdict()
    for folder in folders:
        for path in recordings(folder):
            why = refusal(path)
            if why:
                v.grey("recording-refused", path.relative_to(folder).as_posix(), why)
            else:
                v.green("recording")
    return v


def check(game, folder, pc, commit, cook, src, recorded=()):
    v = check_scenes(game, Path(folder), Path(pc), commit, cook, src)
    v.merge(check_films(game, Path(folder), commit, cook, src))
    v.merge(check_recordings(recorded))
    return v
