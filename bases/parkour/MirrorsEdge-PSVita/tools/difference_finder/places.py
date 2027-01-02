"""Where in the story the objects of chosen classes are, and what the level script around them does.

    python places.py CHAPTERS.tsv PLAIN_DIR --out places.tsv CLASS...

CHAPTERS.tsv and PLAIN_DIR are those of chapter_classes.py. One row per object: chapter, level, class, name, x y z, nearest
checkpoint with its distance in metres, sequence, comment, group of the level editor. An actor has its own place. A Kismet node
has none: its place is that of the actor whose event leads to it, else of an actor it is linked to.
CLASS can also be a guard template, such as AITemplate_SniperCop: then each factory that makes such a
guard is a row.
"""
import argparse, math, struct, sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
from chapter_classes import levels
from me_audit import read_package
from me_scene import Cursor, scalar
from me_sp01_graph import Graph, objects, text

NODES = ("SeqAct_", "SeqEvent_", "SeqEvt_", "SeqVar_", "SeqCond_", "Sequence")
UNIT = 100  # game units in a metre


def place(node):
    return struct.unpack("<3f", node["Location"]) if len(node.get("Location", b"")) == 12 else None


class Level(Graph):
    def __init__(self, path, wanted):
        self.name, self.pkg = path.stem, read_package(path)
        self.kind = {i: self.pkg.class_name(e) for i, e in enumerate(self.pkg.exports, 1)}
        self.nodes, self.incoming = {}, {}
        self.wanted = wanted
        for i, kind in self.kind.items():
            if kind.startswith(NODES) or kind in wanted or kind == "TdCheckpoint":
                self.nodes[i] = self.node(i)
        for i, node in self.nodes.items():
            for output in self.structs(node.get("OutputLinks")):
                for link in self.structs(output.get("Links")):
                    self.incoming.setdefault(scalar(link, "LinkedOp"), []).append(i)

    def node(self, i):
        if i <= 0 or i > len(self.pkg.exports):
            return {}
        if i not in self.nodes:
            e = self.pkg.at(i)
            r = Cursor(self.pkg.data[e.start:e.start + e.size])
            if e.flags & 0x0200000000000000:
                node, _, _, _, count = r.read("iiQII")
                r.take(count * 12 + (4 if node else 0))
            r.take(4)
            try:
                self.nodes[i] = self.tags(r)
            except Exception:  # a component has data before its fields
                self.nodes[i] = {}
        return self.nodes[i]

    def around(self, i):
        """Place of a node: the event that leads to it first, then the actors it is linked to."""
        if place(self.node(i)):
            return place(self.node(i))
        todo, seen = [i], {i}
        linked = None
        while todo:
            n = todo.pop(0)
            node = self.node(n)
            origin = scalar(node, "Originator")
            if origin and place(self.node(origin)):
                return place(self.node(origin))
            for pin in self.structs(node.get("VariableLinks")):
                for var in objects(pin.get("LinkedVariables", bytes(4))):
                    actor = scalar(self.node(var), "ObjValue")
                    linked = linked or (place(self.node(actor)) if actor > 0 else None)
            for up in self.incoming.get(n, []):
                if up not in seen:
                    seen.add(up)
                    todo.append(up)
        return linked

    def sequence(self, i):
        names = []
        up = self.pkg.at(i).outer
        while up > 0:
            e = self.pkg.at(up)
            if self.kind[up] == "Sequence":
                node = self.node(up)
                names.append(text(node["ObjName"]) if "ObjName" in node else e.name)
            up = e.outer
        return ".".join(reversed(names))

    def uses(self, node):
        n = scalar(node, "BotTemplate")
        if n < 0 and self.pkg.imports[-n - 1] in self.wanted:
            yield self.pkg.imports[-n - 1]

    def group(self, i):
        name = self.nodes[i].get("Group", b"")
        return self.name_of(name) if len(name) == 8 else ""

    def rows(self):
        for i in list(self.nodes):
            kinds = [self.kind[i]] if self.kind[i] in self.wanted else list(self.uses(self.nodes[i]))
            for kind in kinds:
                comment = text(self.nodes[i]["ObjComment"]) if "ObjComment" in self.nodes[i] else ""
                yield kind, f"{self.kind[i]}#{i}", self.around(i), self.sequence(i), " ".join(comment.split()), self.group(i)

    def checkpoints(self):
        for i in self.of_type("TdCheckpoint"):
            if place(self.nodes[i]) and "CheckpointName" in self.nodes[i]:
                yield text(self.nodes[i]["CheckpointName"]), place(self.nodes[i])


def scan(job):
    path, wanted = job
    try:
        level = Level(path, wanted)
        return path, list(level.rows()), list(level.checkpoints()), ""
    except Exception as e:
        return path, [], [], f"{type(e).__name__}: {e}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("chapters", type=Path)
    ap.add_argument("plain", type=Path)
    ap.add_argument("classes", nargs="+")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--jobs", type=int, default=2)
    a = ap.parse_args()
    maps = {}
    for chapter, level in levels(a.chapters):
        maps.setdefault(chapter, []).append(a.plain / f"{level}.upk")
    wanted, done = set(a.classes), {}
    with ProcessPoolExecutor(a.jobs) as pool:
        for path, rows, points, error in pool.map(scan, [(p, wanted) for level in maps.values() for p in level], chunksize=4):
            done[path] = rows, points
            if error:
                print(f"not read: {path.name}: {error}")
    lines = 0
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("chapter\tlevel\tclass\tobject\tx\ty\tz\tcheckpoint\tmetres\tsequence\tcomment\tgroup\n")
        for name, paths in maps.items():
            points = [c for p in paths for c in done[p][1]]
            for path in paths:
                for kind, obj, at, sequence, comment, group in done[path][0]:
                    near = min(((math.dist(at, q) / UNIT, n) for n, q in points), default=(0, "")) if at else (0, "")
                    f.write("\t".join((name, path.stem, kind, obj, *(f"{v:.0f}" for v in at or ()), *([""] * (0 if at else 3)),
                                       near[1], f"{near[0]:.0f}" if at else "", sequence, comment, group)) + "\n")
                    lines += 1
    print(lines, "objects in", len(done), "levels")


if __name__ == "__main__":
    main()
