"""Compare the actors of the PC game with ours, start by start, while the player stands still.

    python compare.py PC_DIR OUR_DIR --out DIR [--places places.tsv] [--walk]

Both directories hold MAP.CHECKPOINT.census.tsv: tools/pc_oracle/census.inl writes the PC half,
tools/me_census.h ours. Two PC runs of one start (MAP.CHECKPOINT.census.tsv and
MAP.CHECKPOINT.run2.census.tsv, .run3 ...) give the spread: what already differs between them is dropped.

An actor of the PC is paired with ours by class, name and first place, then by class and name (a car has
driven on before the table starts), then by class and place (the game made it). These questions follow:
  missing  the PC has it, we do not          extra    we have it, the PC does not
  still    it moves on the PC, not here      moves    it moves here, not on the PC
  turns    it turns much more in one game    hidden   seen in one game, hidden in the other
  spins    the same, but only the turning on the spot counts, from one full turn on
  leaves   it goes away on the PC only       stays    it goes away here only
--places is written by places.py for the classes of interest: it gives the level and the editor group of an
actor, and the group PhysXOnly explains many of the hidden ones.
--walk is for runs in which the player goes along a path, each at another speed: the tables are not cut at
the same time, an actor may come and go, and how much it turns counts per second of its life.
OUT/differences.tsv has one row per actor and question, OUT/differences.md the classes with the most
first. `drawn` is the share of the time that the PC drew the actor: above 0, a player who stands at the
start sees it.
"""
import argparse, collections, csv, math, re, sys
from pathlib import Path

STILL, FAR, TURN, WAIT = 5., 100., 8192, 2.   # units, units, rotation units (45 degrees), seconds
SPOT = 50.                                     # units per second: slower is on the spot
NEAR = 1500.                                   # a spawned actor is paired up to this distance
EDGE = 18500.                                  # both tables end 20,000 units from the player: cars cross that line
NOTHING = ("DefaultPhysicsVolume", "PlayerStart", "Trigger", "TdTrigger", "AmbientSound", "MatineeActor", "CrowdReplicationActor", "PrefabInstance",
           "TdPlayerController", "TdPlayerCamera", "TdInventoryManager")  # nothing to see
PATTERN = re.compile(r"Arc\d+$")  # the model of a prefab, which is no actor of the level


class Track:
    """One actor over the time of a run."""

    def __init__(self, cls, name):
        self.cls, self.name = cls, name
        self.at, self.path, self.turn, self.spot, self.shown, self.drawn, self.rows = [], 0., 0, 0, 0, 0, 0
        self.states, self.clips = collections.Counter(), collections.Counter()

    def add(self, time, f):
        p, yaw = tuple(float(v) for v in f[8:11]), int(f[12])
        if self.at:
            step = math.dist(p, self.at[-1][1])
            self.path += step if step > .05 else 0
            turn = abs((yaw - self.at[-1][2] + 32768) % 65536 - 32768)
            self.turn += turn
            self.spot += turn if step < SPOT * (time - self.at[-1][0]) else 0
        self.at.append((time, p, yaw))
        self.shown += f[5] != "1"
        self.drawn += f[6] == "1"
        self.rows += 1
        self.states[f[18]] += 1
        self.clips[f[17]] += 1

    first = property(lambda s: s.at[0][0])
    last = property(lambda s: s.at[-1][0])
    place = property(lambda s: s.at[0][1])


def length(path):
    """Seconds of a run."""
    times = []
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            if line.startswith("T\t"):
                times.append(float(line.split("\t", 4)[3]))
    return times[-1] - times[0] if times else 0.


def read(path, end=math.inf):
    """({id: Track}, last time, first player place); the time starts at the first row."""
    tracks, zero, now, eye = {}, None, 0., None
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            f = line.rstrip("\n").split("\t")
            if f[0] == "T":
                now = float(f[3])
                zero = now if zero is None else zero
                if now - zero > end:
                    break
                eye = eye or tuple(float(v) for v in f[4:7])
            elif f[0] == "A" and len(f) == 20 and not f[3].startswith(NOTHING) and not PATTERN.search(f[4]):
                tracks.setdefault((f[2], f[3], f[4]), Track(f[3], f[4])).add(now - zero, f)
    return tracks, now - (zero or 0), eye


def pairs(pc, ours):
    """[(pc track or None, our track or None)]"""
    left, out = collections.defaultdict(list), []
    for t in ours.values():
        left[t.cls].append(t)
    todo = []
    for t in pc.values():
        same = [o for o in left[t.cls] if o.name == t.name and math.dist(o.place, t.place) < STILL * 4]
        if same:
            left[t.cls].remove(same[0])
            out.append((t, same[0]))
        else:
            todo.append(t)
    for t in list(todo):
        same = [o for o in left[t.cls] if o.name == t.name and o.first == t.first == 0]
        if same:
            o = min(same, key=lambda o: math.dist(o.place, t.place))
            left[t.cls].remove(o)
            todo.remove(t)
            out.append((t, o))
    # The rest: the nearest in place and time of birth goes first.
    near = sorted(((math.dist(o.place, t.place) + 100 * abs(o.first - t.first), i, j) for i, t in enumerate(todo)
                   for j, o in enumerate(left[t.cls]) if math.dist(o.place, t.place) < NEAR), key=lambda n: n[0])
    done, used = {}, set()
    for _, i, j in near:
        key = todo[i].cls, j
        if i not in done and key not in used:
            done[i] = left[todo[i].cls][j]
            used.add(key)
    out += [(t, done.get(i)) for i, t in enumerate(todo)]
    out += [(None, o) for cls, l in left.items() for j, o in enumerate(l) if (cls, j) not in used]
    return out


def inside(track, eye):
    return max(math.dist(eye, track.place), math.dist(eye, track.at[-1][1])) < EDGE


def spin(track, spot=False):
    """Rotation units per second."""
    return (track.spot if spot else track.turn) / max(track.last - track.first, 1)


def judge(a, b, end, eye):
    """Questions with a different answer, as (kind, PC, ours). `end` is the length of the shortest run."""
    if eye and not (inside(a or b, eye) and inside(b or a, eye)):
        return []
    if b is None:
        return [("missing", f"from {a.first:.1f} s", "-")]
    if a is None:
        return [("extra", "-", f"from {b.first:.1f} s")]
    out = []
    if a.path > FAR and b.path < STILL:
        out.append(("still", f"{a.path:.0f} units", f"{b.path:.0f}"))
    if b.path > FAR and a.path < STILL:
        out.append(("moves", f"{a.path:.0f} units", f"{b.path:.0f}"))
    if max(a.turn, b.turn) > TURN and max(spin(a), spin(b)) > 4 * min(spin(a), spin(b)):
        out.append(("turns", f"{a.turn * 360 // 65536} degrees in {a.last - a.first:.0f} s", f"{b.turn * 360 // 65536} in {b.last - b.first:.0f} s"))
    elif max(a.spot, b.spot) > 8 * TURN and max(spin(a, True), spin(b, True)) > 4 * min(spin(a, True), spin(b, True)):
        out.append(("spins", f"{a.spot * 360 // 65536} degrees on the spot in {a.last - a.first:.0f} s", f"{b.spot * 360 // 65536} in {b.last - b.first:.0f} s"))
    if (a.shown == 0) != (b.shown == 0):
        out.append(("hidden", "hidden" if a.shown == 0 else "shown", "hidden" if b.shown == 0 else "shown"))
    if a.last < end - WAIT and b.last > a.last + WAIT and end < math.inf:
        out.append(("leaves", f"at {a.last:.1f} s", "stays"))
    if b.last < end - WAIT and a.last > b.last + WAIT and end < math.inf:
        out.append(("stays", "stays", f"at {b.last:.1f} s"))
    return out


def origins(path):
    """{class: [(place, level, group)]}"""
    out = collections.defaultdict(list)
    if path:
        with open(path, encoding="utf-8") as f:
            for r in csv.DictReader(f, delimiter="\t"):
                if r["x"]:
                    out[r["class"]].append(((float(r["x"]), float(r["y"]), float(r["z"])), r["level"], r["group"]))
    return out


def key(track):
    return track.cls, re.sub(r"_\d+$", "", track.name), tuple(round(v / 200) for v in track.place)


def compare(pc_files, our_file, walk=False, until=math.inf):
    """Rows of one start, of the first `until` seconds; what differs between two PC runs is dropped."""
    end = math.inf if walk else min(until, *(length(p) for p in (*pc_files, our_file)))  # a run is short when the player dies in it
    ours, _, _ = read(our_file, end)
    runs = [read(p, end) for p in pc_files]
    pc, _, start = runs[0]
    eye = None if walk else start
    unsure = set()
    for other, _, _ in runs[1:]:
        for a, b in pairs(pc, other):
            for kind, *_ in judge(a, b, end, eye):
                unsure.add((key(a or b), {"missing": "extra", "extra": "missing"}.get(kind, kind)))
                unsure.add((key(a or b), kind))
    for a, b in pairs(pc, ours):
        t = a or b
        for kind, here, there in judge(a, b, end, eye):
            if (key(t), kind) not in unsure:
                yield dict(question=kind, cls=t.cls, name=t.name, pc=here, ours=there, drawn=f"{a.drawn / a.rows:.2f}" if a else "",
                           metres=f"{math.dist(start, t.place) / 100:.0f}", x=f"{t.place[0]:.0f}", y=f"{t.place[1]:.0f}", z=f"{t.place[2]:.0f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pc", type=Path)
    ap.add_argument("ours", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--places", type=Path)
    ap.add_argument("--walk", action="store_true")
    a = ap.parse_args()
    known = origins(a.places)
    a.out.mkdir(parents=True, exist_ok=True)
    rows, starts, alone = [], 0, []
    for path in sorted(a.ours.glob("*.census.tsv")):
        start = path.name.removesuffix(".census.tsv")
        runs = sorted(a.pc.glob(f"{start}.census.tsv")) + sorted(a.pc.glob(f"{start}.run*.census.tsv"))
        if not runs:
            alone.append(start)
            continue
        found = [dict(start=start, **r) for r in compare(runs, path, a.walk)]
        print(f"{start}: {len(found)} differences, {sum(float(r['drawn'] or 0) > 0 for r in found)} of things that the PC drew, {len(runs)} PC runs")
        for r in found:
            at, story = tuple(float(r[c]) for c in "xyz"), start.split("_")[0] + "_"
            away, r["level"], r["group"] = min(((math.dist(p, at), l, g) for p, l, g in known[r["cls"]] if l.startswith(story)), default=(0, "", ""))
            if away > STILL * 4:
                r["level"] = r["group"] = ""
        rows += found
        starts += 1
    with open(a.out / "differences.tsv", "w", encoding="utf-8", newline="\n") as f:
        w = csv.DictWriter(f, ["start", "question", "cls", "name", "pc", "ours", "drawn", "metres", "x", "y", "z", "level", "group"], delimiter="\t", lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    groups = collections.defaultdict(list)
    for r in rows:
        groups[r["question"], r["cls"], "PhysXOnly" if r["group"] == "PhysXOnly" else ""].append(r)
    order = sorted(groups.items(), key=lambda g: (-sum(float(r["drawn"] or 0) > 0 for r in g[1]), -len({r["start"] for r in g[1]}), -len(g[1])))
    with open(a.out / "differences.md", "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# Actors that differ while the player {'walks' if a.walk else 'stands still'}: {starts} starts\n\n")
        if alone:
            f.write(f"No PC table for: {', '.join(alone)}\n\n")
        f.write("| Question | Class | Group | Drawn on the PC | All | Starts | Example |\n|---|---|---|---|---|---|---|\n")
        for (kind, cls, group), l in order:
            best = max(l, key=lambda r: float(r["drawn"] or 0))
            f.write(f"| {kind} | {cls} | {group} | {sum(float(r['drawn'] or 0) > 0 for r in l)} | {len(l)} | {len({r['start'] for r in l})} | "
                    f"{best['start']}: {best['name']}, PC {best['pc']}, ours {best['ours']}, {best['metres']} m |\n")


if __name__ == "__main__":
    sys.exit(main())
