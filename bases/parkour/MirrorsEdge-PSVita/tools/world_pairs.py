#!/usr/bin/env python3
"""Compares two worlds object by object: world_pairs.py A.dump B.dump [--births] [--width 230]

ME_ROUTE_DUMP=TICK,TICK of me_auto_player writes the dumps. A hash says that two worlds differ. This says which property
of which object, also when the two runs made their objects in another order.

Loaded objects are paired by class and path. The same place of the same property of a pair gives further pairs, so
guards, controllers and weapons are paired by who refers to them. Where references disagree, the pair that most of them
name counts, and the others are differences.
The times at which an object was made are counted apart; --births lists them too. Exit code 0: nothing else differs."""
import argparse
import bisect
import collections
import re
import sys

BIRTHS = {"CreationTime", "SpawnTime", "NetUpdateTime", "noise1time"}
TOKEN = re.compile(r'"[^"]*"|\S+')


class World:
    def __init__(self, path):
        self.objects, self.order, self.actors = {}, [], None
        row = None
        with open(path, encoding="utf-8", errors="replace") as lines:
            for line in lines:
                line = line.rstrip("\n")
                if self.actors is None:
                    if not line.startswith("ACTORS "):
                        raise SystemExit(f"{path}: not a dump of a world")
                    self.actors = line.split()[1:]
                elif line.startswith("O #"):
                    _, key, origin, cls, name = line.split(" ", 4)
                    row = {"origin": origin, "class": cls, "path": name, "values": {}}
                    self.objects[key] = row
                    self.order.append(key)
                else:
                    name, _, value = line.partition(" ")
                    row["values"][name] = value

    def loaded(self):
        names = collections.defaultdict(list)
        for key in self.order:
            row = self.objects[key]
            if row["origin"] == "loaded":
                names[row["class"], row["path"]].append(key)
        return names


class Pairs:
    def __init__(self, a, b):
        self.a, self.b = a, b
        self.to_b, self.to_a = {}, {}
        self.differences = collections.defaultdict(list)
        others = b.loaded()
        found = []
        for name, keys in a.loaded().items():
            if len(keys) == len(others.get(name, ())):  # one name, several objects: in the order they were loaded
                found += [pair for pair in zip(keys, others[name]) if self.pair(*pair)]
        # A reference that differs would pair two strangers, and all that belongs to them after that. So each round
        # collects what all new pairs say, and the pair that most references name comes first.
        while found:
            votes = collections.Counter()
            for x, y in found:
                for _, s, t in self.values(x, y):
                    if len(s) == len(t):
                        votes.update((m, n) for m, n in zip(s, t) if m[0] == n[0] == "#" and m not in self.to_b)
            found = [pair for pair, _ in votes.most_common() if self.pair(*pair)]
        for x, y in self.to_b.items():
            self.compare(x, y)

    def values(self, x, y):
        a, b = self.a.objects[x]["values"], self.b.objects[y]["values"]
        for name in {**a, **b}:
            u, v = a.get(name, "(absent)"), b.get(name, "(absent)")
            if u != v or "#" in u:
                yield name, TOKEN.findall(u), TOKEN.findall(v)

    def pair(self, x, y):
        if x in self.to_b or y in self.to_a or x not in self.a.objects or y not in self.b.objects:
            return False
        if self.a.objects[x]["class"] != self.b.objects[y]["class"]:
            return False
        self.to_b[x], self.to_a[y] = y, x
        return True

    def same(self, m, n):
        if m[0] != "#" or n[0] != "#":
            return m == n
        if m in self.to_b or n in self.to_a:
            return self.to_b.get(m) == n
        return m not in self.a.objects and n not in self.b.objects  # both point to an object that is gone

    def compare(self, x, y):
        row = self.a.objects[x]
        for name, s, t in self.values(x, y):
            if len(s) != len(t) or not all(self.same(m, n) for m, n in zip(s, t)):
                self.differences[row["class"], name].append((row["path"], " ".join(s), " ".join(t)))

    def moved(self):
        """The actors of A that stand elsewhere in the list of B: (place in A, place in B, actor)."""
        places = {key: i for i, key in enumerate(self.b.actors)}
        rows = [(i, places.get(self.to_b.get(key)), key) for i, key in enumerate(self.a.actors)]
        paired = [row for row in rows if row[1] is not None]
        # The longest run of actors that keep their order stays, the others have moved.
        tails, last, before = [], [], {}
        for row in paired:
            i = bisect.bisect_left(tails, row[1])
            before[row] = last[i - 1] if i else None
            tails[i:i + 1], last[i:i + 1] = [row[1]], [row]
        kept, row = set(), last[-1] if last else None
        while row:
            kept.add(row)
            row = before[row]
        return [row for row in paired if row not in kept]

    def alone(self):
        return ([k for k in self.a.order if k not in self.to_b], [k for k in self.b.order if k not in self.to_a])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("a")
    parser.add_argument("b")
    parser.add_argument("--births", action="store_true", help="list the times at which objects were made too")
    parser.add_argument("--moved", type=int, default=12, help="how many of the actors out of order to list")
    parser.add_argument("--width", type=int, default=230)
    options = parser.parse_args()
    a, b = World(options.a), World(options.b)
    pairs = Pairs(a, b)
    alone = pairs.alone()
    made = [sum(o["origin"] == "made" for o in w.objects.values()) for w in (a, b)]
    births = sum(len(rows) for (_, name), rows in pairs.differences.items() if name in BIRTHS)
    shown = {k: v for k, v in pairs.differences.items() if options.births or k[1] not in BIRTHS}
    print(f"objects {len(a.objects)} and {len(b.objects)}, made in the game {made[0]} and {made[1]}, paired {len(pairs.to_b)}")
    moved = pairs.moved()
    print(f"actors {len(a.actors)} and {len(b.actors)}, out of order: {len(moved)}")
    for i, j, key in moved[:options.moved]:
        print(f"  {a.objects[key]['class']} {a.objects[key]['path'].rsplit('.', 1)[-1]}: place {i} | {j}")
    print(f"properties that differ: {sum(map(len, shown.values()))}, and {births} times of creation")
    for (cls, name), rows in sorted(shown.items()):
        path, u, v = rows[0]
        half = max(20, (options.width - len(cls) - len(name) - 40) // 2)
        print(f"  {cls}.{name}: {len(rows)}, {path.rsplit('.', 1)[-1]}: {u[:half].strip()} | {v[:half].strip()}")
    # Nothing that has a pair refers to these, mostly parts of destroyed actors that wait for the collection.
    counts = [collections.Counter(w.objects[k]["class"] for k in keys) for w, keys in zip((a, b), alone)]
    if any(counts):
        live = [sum(k in actors for k in keys) for actors, keys in zip((set(a.actors), set(b.actors)), alone)]
        print(f"not compared, nobody refers to them: {len(alone[0])} and {len(alone[1])}, of these in the list of actors "
              f"{live[0]} and {live[1]}")
        for cls in sorted({**counts[0], **counts[1]}):
            if counts[0][cls] != counts[1][cls]:
                print(f"  {cls}: {counts[0][cls]} and {counts[1][cls]}")
    unequal = bool(shown) or bool(moved) or counts[0] != counts[1]
    return 1 if unequal else 0


if __name__ == "__main__":
    sys.exit(main())
