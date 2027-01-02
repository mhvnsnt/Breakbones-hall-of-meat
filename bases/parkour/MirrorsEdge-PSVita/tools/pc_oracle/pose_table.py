"""Read a table of record_pose.py (pose.inl writes it and explains its rows).

    python pose_table.py TABLE.pose.tsv --fields mirrorsedge.json

Prints what the table holds: the ticks of each label, the meshes, and each control and aim node with the fields that
changed. mirrorsedge.json is the list of classes of UE3-RE; it gives the names to the words of memory.
"""
import argparse
import json
import struct
import sys
from collections import defaultdict


class Table:
    """ticks [(tick, frame, dt, time, label)], meshes {id: (owner, class, name)}, names {mesh: {bone: index}},
    bones {(tick, mesh): [12 floats per bone]}, objects {id: (class, name, kind)}, changes {id: [(tick, {offset: word})]},
    clips {(tick, mesh): [(clip, weight, time)]}."""

    def __init__(self, lines):
        self.ticks, self.meshes, self.names, self.bones = [], {}, {}, {}
        self.objects, self.changes, self.clips = {}, defaultdict(list), defaultdict(list)
        for line in lines:
            kind, *c = line.rstrip("\n").split("\t")
            if kind == "T":
                self.ticks.append((int(c[0]), int(c[1]), float(c[2]), float(c[3]), c[4]))
            elif kind == "M":
                self.meshes[int(c[1])] = tuple(c[2:5])
            elif kind == "N":
                self.names[int(c[0])] = {name: int(i) for i, name in (x.split("=", 1) for x in c[1:])}
            elif kind == "B":
                row = self.bones.setdefault((int(c[0]), int(c[1])), [])
                if int(c[2]) != len(row):
                    raise ValueError(f"bone {c[2]} of mesh {c[1]} at tick {c[0]}, {len(row)} expected")
                row.append([float(x) for x in c[3:15]])
            elif kind == "O":
                self.objects[int(c[1])] = tuple(c[2:5])
            elif kind == "W":
                self.changes[int(c[1])].append((int(c[0]), {int(o, 16): int(w, 16) for o, w in (x.split(":") for x in c[2:])}))
            elif kind == "S":
                self.clips[int(c[0]), int(c[1])].append((c[2], float(c[3]), float(c[4])))

    def words(self, thing, tick):
        """The memory of an object at a tick: {offset: word}."""
        out = {}
        for at, new in self.changes[thing]:
            if at > tick:
                break
            out.update(new)
        return out

    def series(self, thing, offset, kind="f"):
        """[(tick, value)] of one word, at each tick where the object was written."""
        return [(t, struct.unpack("<" + kind, struct.pack("<I", new[offset]))[0]) for t, new in self.changes[thing] if offset in new]


class Fields:
    """Names of the words of a class, its parents included."""

    def __init__(self, path):
        with open(path, encoding="utf-8") as f:
            self.classes = json.load(f)["classes"]

    def of(self, cls):
        out = {}
        cls = next((c for c in ("U" + cls, "A" + cls) if c in self.classes), None)
        while cls in self.classes:
            for offset, size, count, kind, name in self.classes[cls]["fields"]:
                for i in range(0, max(size * max(count, 1), 4), 4):
                    out.setdefault(offset + i, (name + (f"+{i}" if i else ""), kind))
            cls = self.classes[cls].get("super")
        return out


def value(word, kind):
    return round(struct.unpack("<f", struct.pack("<I", word))[0], 4) if "loat" in kind or kind in ("Vector", "struct") else word - (word >> 31 << 32)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("table")
    ap.add_argument("--fields")
    a = ap.parse_args()
    with open(a.table, encoding="utf-8") as f:
        t = Table(f)
    names = Fields(a.fields) if a.fields else None
    runs = []
    for tick, _, dt, _, label in t.ticks:
        if not runs or runs[-1][0] != label:
            runs.append([label, tick, tick])
        runs[-1][2] = tick
    print("ticks", len(t.ticks), " ".join(f"{label}:{a}-{b}" for label, a, b in runs), "steps", sorted({round(x[2], 5) for x in t.ticks}))
    for m, row in t.meshes.items():
        rows = [k for k in t.bones if k[1] == m]
        print("mesh", m, *row, "ticks", len(rows), "bones", len(t.bones[rows[0]]) if rows else 0, "names", len(t.names.get(m, {})))
    for thing, (cls, name, kind) in t.objects.items():
        seen = defaultdict(set)
        for _, new in t.changes[thing]:
            for offset, word in new.items():
                seen[offset].add(word)
        table = names.of(cls) if names else {}
        moved = [f"{table.get(o, (hex(o), ''))[0]}:{len(w)}" for o, w in sorted(seen.items()) if len(w) > 1]
        print(kind, cls, name, "changed", " ".join(moved) or "nothing")
    return 0


if __name__ == "__main__":
    sys.exit(main())
