"""Does each difference show on the PC, along the path of a person who played the chapter?

    python chapter_proof.py --views DIR --cook DIR --survey survey.tsv --chapter SP01b --places places.tsv...
                            --ours DIR --out DIR SESSION/play.csv...

DIR of --views is written by pc_oracle/views.py: for each view the picture with and without each effect,
the components that the PC drew and the volumes around the player. --cook holds ZONE/scene/components.tsv
and material-graph.tsv of our cooked levels: they give the materials of a component by its name. --ours
has our picture of the same view as VIEW.ours.ppm. SESSION is a recording of pc_oracle/human.py.

Writes OUT/chapter.tsv, OUT/chapter.md and OUT/TOPIC.png: the PC, then the PC without the effect when it
is one that can be switched off, then our picture. A topic is `yes` only when the PC shows it in at least one view; `not seen` says that these views
do not show it, not that the chapter never does.
"""
import argparse, collections, csv, re, sys
from pathlib import Path

csv.field_size_limit(1 << 30)
EFFECTS = {"decals on walls and floors": "decals", "fog": "fog", "lens flares": "flares", "bloom": "bloom", "focus": "focus"}
MOVES = re.compile(r"\b(?:MaterialExpression)?(Panner|Rotator|Cosine|Sine|Time)\b")
REVERB = ("Default", "Bathroom", "StoneRoom", "Auditorium", "ConcertHall", "Cave", "Hallway", "StoneCorridor", "Alley", "Forest",
          "City", "Mountains", "Quarry", "Plain", "ParkingLot", "SewerPipe", "Underwater", "SmallRoom", "MediumRoom", "LargeRoom",
          "MediumHall", "LargeHall", "Plate")  # EReverbPreset of the engine
SEEN = .001  # share of the picture that must change beyond the noise


def table(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))


def words(name):
    """The last part of an object path, in small letters: packages are named differently in the two games."""
    return name.rsplit(".", 1)[-1].lower()


class Cook:
    """What our cooked levels know of a component of the PC: its materials, and which of them move or mirror."""

    def __init__(self, folder, survey, chapter):
        self.materials, self.moves, self.mirrors = collections.defaultdict(set), {}, set()
        for zone in sorted(folder.glob("*/scene")):
            draws = {r["draw"]: r for r in table(zone / "components.tsv")}
            for r in draws.values():
                self.materials[r["component"].lower()].add(words(r["material"]))
            for r in table(zone / "material-graph.tsv"):
                if r["draw"] in draws:
                    name = words(draws[r["draw"]]["material"])
                    if hit := MOVES.findall(r["recipe_v1"]):
                        self.moves[name] = " ".join(sorted(set(hit)))
                    if r["reflection"] == "1":
                        self.mirrors.add(name)
        self.limits = {}
        for r in table(survey):
            if r["zone"].startswith(chapter) and r["kind"] == "material" and re.search("unrepresentable|blend-not|cutout-by", r["reason"]):
                self.limits[words(r["object"])] = r["reason"]

    def of(self, row):
        named = {words(m) for m in row["materials"].split() if m != "-"}
        return named | self.materials.get(row["component"].lower(), set())


def size(row):
    return float(row["radius"]) / max(float(row["distance"]), 1)


def seen_by(cook, shown, wanted):
    """{view: components with a wanted material}, nearest and largest first."""
    out = {}
    for view, rows in shown.items():
        hit = [r for r in rows if wanted(cook.of(r), r)]
        if hit:
            out[view] = sorted(hit, key=size, reverse=True)
    return out


def shots(sessions):
    """Bullets fired by guards, by checkpoint: the ammunition of their weapons goes down."""
    fired, guards = collections.Counter(), collections.defaultdict(set)
    for play in sessions:
        at, point, last = {}, play.parent.name.split("_", 2)[-1], {}
        with open(play, encoding="utf-8", errors="replace") as f:
            for r in csv.DictReader(f):
                point = r["checkpoint"] if r["checkpoint"] not in ("", "-", None) else point
                at[r["tick"]] = point
        with open(f"{play}.bots", encoding="utf-8", errors="replace") as f:
            for line in f:
                b = line.rstrip("\n").split("\t")
                if b[0] == "B" and len(b) > 24:
                    now, before = int(b[21]), last.get(b[2])
                    if before is not None and 0 <= now < before:
                        fired[at.get(b[1], point)] += before - now
                        guards[at.get(b[1], point)].add((play, b[2]))
                    last[b[2]] = now
    return fired, guards


def echoes(folder, order):
    """[(checkpoint, echo)] at each change along the path; the volume with the highest priority wins."""
    out = []
    for view in order:
        path = folder / f"{view}.within.tsv"
        rows = [r for r in table(path) if int(r["reverb"]) >= 0] if path.exists() else None
        if rows is None:
            continue
        best = max(rows, key=lambda r: float(r["priority"]), default=None)
        kind = int(best["reverb"]) if best else 0
        name = REVERB[kind] if kind < len(REVERB) else str(kind)
        if not out or out[-1][1] != name:
            out.append((view.split(".")[1], name))
    return out


def pair(views, ours, view, effect, path):
    from PIL import Image
    shots = [views / f"{view}.all0.bmp"] + ([views / f"{view}.{effect}.bmp"] if effect else []) + [ours / f"{view}.ours.ppm"]
    if not all(p.exists() for p in shots):
        return ""
    size = Image.open(shots[0]).size
    out = Image.new("RGB", ((size[0] + 8) * len(shots) - 8, size[1]), "white")
    for i, p in enumerate(shots):
        out.paste(Image.open(p).convert("RGB").resize(size), (i * (size[0] + 8), 0))
    out.save(path)
    return path.name


def main():
    ap = argparse.ArgumentParser()
    for name in ("views", "cook", "survey", "ours", "out"):
        ap.add_argument(f"--{name}", type=Path, required=True)
    ap.add_argument("--places", type=Path, nargs="*", default=[])
    ap.add_argument("--chapter", required=True)
    ap.add_argument("sessions", nargs="+", type=Path)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    cook = Cook(a.cook, a.survey, a.chapter)
    changes = table(a.views / "views.tsv")
    order = list(dict.fromkeys(r["view"] for r in changes))
    shown = {v: table(a.views / f"{v}.visible.tsv") for v in order if (a.views / f"{v}.visible.tsv").exists()}
    placed = collections.Counter(r["class"] for p in a.places for r in table(p) if r["chapter"] == a.chapter)
    rows = []

    def add(topic, seen, number, view="", where=(), effect=""):
        picture = pair(a.views, a.ours, view, effect, a.out / f"{topic.replace(' ', '-')}.png") if view else ""
        rows.append(dict(topic=topic, seen=seen, number=number, where=" ".join(dict.fromkeys(where)), view=view, picture=picture))

    for topic, effect in EFFECTS.items():
        of = [r for r in changes if r["effect"] == effect]
        hit = [r for r in of if float(r["changed"]) - float(r["noise"]) > SEEN]
        best = max(hit, key=lambda r: (float(r["changed"]) - float(r["noise"])) * float(r["mean"]), default=None)
        saved = sorted(int(r["saved"]) for r in of)
        share = sorted(100 * float(r["changed"]) for r in hit)
        text = f"{len(hit)} of {len(of)} views"
        if hit:
            text += f"; changes {share[len(share) // 2]:.1f} % of the picture (median), {share[-1]:.1f} % at most"
        if effect == "decals" and saved:
            text += f"; draw calls: median {saved[len(saved) // 2]}, at most {saved[-1]}"
        add(topic, "yes" if hit else "not seen", text, best["view"] if best else "", (r["view"].split(".")[1] for r in hit), effect)

    def materials(topic, wanted, names):
        hit = seen_by(cook, shown, wanted)
        best = max(hit, key=lambda v: size(hit[v][0]), default="")
        used = collections.Counter(n for l in hit.values() for r in l for n in names(cook.of(r), r))
        text = f"{len(hit)} of {len(shown)} views; {len({r['component'] for l in hit.values() for r in l})} objects"
        if used:
            text += "; most often " + ", ".join(n for n, _ in used.most_common(3))
        add(topic, "yes" if hit else "not seen", text, best, (v.split(".")[1] for v in hit))

    materials("moving surfaces", lambda m, r: m & cook.moves.keys(), lambda m, r: m & cook.moves.keys())
    materials("reflections", lambda m, r: m & cook.mirrors, lambda m, r: m & cook.mirrors)
    materials("simplified surfaces", lambda m, r: m & cook.limits.keys(), lambda m, r: m & cook.limits.keys())
    materials("loose objects", lambda m, r: r["owner_class"].startswith(("KActor", "KAsset")), lambda m, r: [r["owner"].rsplit(".", 1)[-1]])

    fired, guards = shots(a.sessions)
    add("bullet impacts", "yes" if fired else "not seen",
        f"{sum(fired.values())} bullets fired by guards: " + ", ".join(f"{p} {n}" for p, n in fired.items()), "", fired)
    path = echoes(a.views, order)
    kinds = list(dict.fromkeys(k for _, k in path))
    add("echo and rooms", "yes" if len(kinds) > 1 else "not seen",
        f"{len(path) - 1} changes, {len(kinds)} kinds: " + ", ".join(f"{p} {k}" for p, k in path), "", (p for p, _ in path))
    tracks = placed["InterpTrackToggle"] + placed["InterpTrackFloatParticleParam"] + placed["SeqAct_SetParticleSysParam"]
    add("effects switched by a cutscene", "placed" if tracks else "no", f"{tracks} tracks and actions in the levels of the chapter")

    with open(a.out / "chapter.tsv", "w", encoding="utf-8", newline="\n") as f:
        w = csv.DictWriter(f, rows[0], delimiter="\t", lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    with open(a.out / "chapter.md", "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# {a.chapter}: what the PC shows along the recorded path ({len(order)} views)\n\nPictures: the PC, the PC without the effect when it can be switched off, ours.\n\n")
        f.write("| Topic | Seen on the PC | Number | Picture |\n|---|---|---|---|\n")
        f.writelines(f"| {r['topic']} | {r['seen']} | {r['number']} | {r['picture'] and '[' + r['picture'] + '](' + r['picture'] + ')'} |\n" for r in rows)
    for r in rows:
        print(f"{r['topic']:32} {r['seen']:9} {r['number'][:150]}")


if __name__ == "__main__":
    sys.exit(main())
