"""Join what is written, placed, missing and hidden into one ranked list of differences.

    python rank.py --reports DIFFERENCE_FINDER_DIR --scan CAMPAIGN_SCAN_DIR

Reads topics.tsv (the register, by hand) and the tables made by the other tools (by command):
hidden.tsv, states.tsv, classes.tsv, gaps.tsv, survey.tsv. Writes ranked.tsv, ranked.md and
unjudged.tsv in the reports folder. unjudged.tsv lists every reachable gap that no topic claims:
it is the honest rest, not a list of things that are fine.
Rank = notice squared x chapters x state (absent 1, part 0.6, unknown 0.4, same 0).
"""
import argparse, csv, json, re, sys
from collections import Counter, defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
GROUPS = {"A": "A. The player cannot go on, or the play differs", "B": "B. Seen or heard all the time", "C": "C. Detail"}
WEIGHT = {"absent": 1, "part": .6, "unknown": .4, "verify": .4, "same": 0}


def table(path):
    with open(path, encoding="utf-8") as f:
        return list(csv.DictReader((l for l in f if not l.startswith("#")), delimiter="\t", quoting=csv.QUOTE_NONE))


class World:
    def __init__(self, reports, scan, classes_json):
        parents = json.loads(Path(classes_json).read_text(encoding="utf-8"))["classes"]
        self.up = {n[1:]: c["super"][1:] for n, c in parents.items()}
        self.placed, self.reach = defaultdict(Counter), defaultdict(set)
        with open(reports / "classes.tsv", encoding="utf-8") as f:
            for chapter, name, count in (l.rstrip("\n").split("\t") for l in f):
                if name.startswith("Default__"):
                    continue
                self.placed[name][chapter] += int(count)
                self.climb(name, chapter)
        self.missing, self.actions = defaultdict(set), defaultdict(Counter)
        with open(reports / "gaps.tsv", encoding="utf-8") as f:
            for c in (l.rstrip("\n").split("\t") for l in f):
                if c[0] == "native":
                    self.missing[c[2].split(".", 1)[1]].add(c[1])
                elif c[0] == "class":
                    self.climb(c[2], c[1])
                elif c[0] == "action":
                    self.actions[c[2].split(".", 1)[1]][c[1]] += int(c[3])
        self.hidden = {(r["class"], r["name"]): r for r in table(reports / "hidden.tsv")}
        self.states = {(r["class"], r["slot"]): r for r in table(reports / "states.tsv")}
        self.materials = defaultdict(Counter)
        with open(scan / "survey.tsv", encoding="utf-8") as f:
            for c in (l.rstrip("\n").split("\t") for l in f):
                if len(c) > 4 and c[2] == "material":
                    self.materials[c[4]][c[0].split()[0]] += 1

    def line(self, name):
        while name:
            yield name
            name = self.up.get(name)

    def climb(self, name, chapter):
        for n in self.line(name):
            self.reach[n].add(chapter)

    def key(self, key):
        """(chapters, objects) of one key of the register."""
        kind, name = key.split(":", 1)
        if kind in ("class", "action"):
            return {c for c, n in self.placed[name].items() if n}, sum(self.placed[name].values())
        if kind == "kin":  # the class and every class made from it; the PC class list has no script-only class, so by name too
            kin = [n for child, n in self.placed.items() if name in self.line(child) or child.startswith(name + "_")]
            return {c for n in kin for c in n if n[c]}, sum(sum(n.values()) for n in kin)
        if kind == "native":
            if name not in self.missing:
                raise KeyError(f"{key} has a handler now")
            return self.missing[name], 0
        if kind == "hidden":
            cls, slot = name.split(".")
            if (cls, slot) not in self.hidden:
                raise KeyError(f"{key} is not a hidden function")
            return self.reach[cls], 0
        if kind == "material":
            hits = [n for why, n in self.materials.items() if name in why]
            return {c for n in hits for c in n}, sum(sum(n.values()) for n in hits)
        if kind == "level":
            return {name}, 0
        raise KeyError(key)


def ranked(world, topics):
    rows, stale = [], []
    for t in topics:
        chapters, objects = set(), 0
        for key in t["keys"].split():
            try:
                c, n = world.key(key)
            except KeyError as e:
                stale.append(f"{t['topic']}: {e.args[0]}")
                continue
            # A hidden function of a common class says nothing about where its effect shows when a placed class does.
            if not (key.startswith(("hidden:", "native:")) and any(k.startswith(("class:", "action:", "kin:")) for k in t["keys"].split())):
                chapters |= c
            objects += n
        # No name found is no proof: a script or a general path can do the work.
        state = "verify" if t["basis"] == "name" and t["state"] != "same" else t["state"]
        score = round(int(t["notice"]) ** 2 * len(chapters) * WEIGHT[state])
        rows.append(dict(t, state=state, chapters=chapters, objects=objects, score=score))
    return sorted(rows, key=lambda r: (-r["score"], r["topic"])), stale


GENERIC = {"Object", "Actor", "Info", "Component", "ActorComponent", "PrimitiveComponent", "MeshComponent", "StaticMeshComponent", "SequenceObject",
           "SequenceOp", "SequenceAction", "SequenceEvent", "SeqAct_Latent", "InterpTrack", "InterpTrackFloatBase", "InterpTrackVectorBase", "Volume",
           "Brush", "NavigationPoint", "Pawn", "GamePawn", "Texture", "Texture2D", "Surface", "ParticleModule", "SoundNode", "MaterialExpression", None}


def named_in_source(world, topics, root):
    """Topic -> placed classes, or parents of them, that our engine or cook names. An `absent` topic with a
    name here was read by a person: the class may be handled through its parent, as the crowd is."""
    words = set()
    for f in [*(root / "src").rglob("*"), *(root / "tools").glob("me_*")]:
        if f.suffix in (".cpp", ".h", ".inl") and f.name != "me_native_gaps.cpp":
            words |= set(re.findall(r"\w+", f.read_text(encoding="utf-8", errors="replace")))
    found = {}
    for t in topics:
        names = []
        for key in t["keys"].split():
            kind, name = key.split(":", 1)
            while kind in ("class", "action", "kin") and name not in GENERIC:
                if name in words and name not in names:
                    names.append(name)
                name = world.up.get(name)
        found[t["topic"]] = names
    return found


def unjudged(world, topics):
    keys = {k for t in topics for k in t["keys"].split()}
    taken = lambda kind, name: f"{kind}:{name}" in keys
    for (cls, name), r in world.hidden.items():
        s = world.states.get((cls, r["slot"]))
        if s and s["state"] in ("absent", "part", "named", "opaque") and world.reach[cls] and not taken("hidden", f"{cls}.{name}"):
            yield "hidden", f"{cls}.{name}", s["state"], len(world.reach[cls]), s["missing"] or r["address"]
    for name, where in world.missing.items():
        if not taken("native", name):
            yield "native", name, "absent", len(where), ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reports", type=Path, required=True)
    ap.add_argument("--scan", type=Path, required=True)
    ap.add_argument("--classes", type=Path, required=True, help="class list of the PC executable (mirrorsedge.json)")
    ap.add_argument("--topics", type=Path, default=HERE / "topics.tsv")
    a = ap.parse_args()
    world, topics = World(a.reports, a.scan, a.classes), table(a.topics)
    rows, stale = ranked(world, topics)
    named = named_in_source(world, topics, HERE.parents[1])
    with open(a.reports / "ranked.tsv", "w", encoding="utf-8", newline="\n") as f:
        f.write("rank\tgroup\tscore\tstate\tbasis\tnotice\ttopic\tchapters\tobjects\twhere\tplayer\tproof\tnamed_in_source\n")
        for i, r in enumerate(rows, 1):
            f.write(f"{i}\t{r['group']}\t{r['score']}\t{r['state']}\t{r['basis']}\t{r['notice']}\t{r['topic']}\t{len(r['chapters'])}\t{r['objects']}\t"
                    f"{' '.join(sorted(r['chapters']))}\t{r['player']}\t{r['proof']}\t{' '.join(named[r['topic']])}\n")
    with open(a.reports / "ranked.md", "w", encoding="utf-8", newline="\n") as f:
        for group, title in GROUPS.items():
            f.write(f"\n## {title}\n\n| # | State | Proof | What a player notices | Chapters | Placed |\n|---|---|---|---|---|---|\n")
            for i, r in enumerate(rows, 1):
                if r["group"] == group:
                    f.write(f"| {i} | {r['state']} | {r['basis']} | {r['player']} | {len(r['chapters'])} of 11 | {r['objects'] or ''} |\n")
    rest = sorted(unjudged(world, topics), key=lambda r: (r[0], r[2], -r[3], r[1]))
    with open(a.reports / "unjudged.tsv", "w", encoding="utf-8", newline="\n") as f:
        f.write("kind\tname\tstate\tchapters\tdetail\n")
        f.writelines("\t".join(map(str, r)) + "\n" for r in rest)
    print(f"{len(rows)} topics; not judged:", dict(Counter(f"{k} {s}" for k, _, s, _, _ in rest)))
    for s in stale:
        print("CHECK", s)
    return bool(stale)


if __name__ == "__main__":
    sys.exit(main())
