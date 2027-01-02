"""The policemen and helicopters of a recorded game (pc_oracle/human.py) as a table for compare.py.

    python human_census.py SESSION/play.csv --from CHECKPOINT --out MAP.CHECKPOINT.census.tsv [--every 6]

Columns are those of tools/pc_oracle/census.inl. The recording has no animation and no `drawn`: every
actor in it counts as drawn when it is within 60 m of the player. The table starts when CHECKPOINT
becomes active and ends at the next death or reload of the player.
"""
import argparse, csv, math, sys
from pathlib import Path

UNIT_SEEN = 6000.


def ticks(play, start):
    """{tick: (time, x, y, z, pitch, yaw)} of the part, in seconds of the wall clock."""
    out, on, began = {}, False, None
    point = play.parent.name.split("_", 2)[-1]
    with open(play, encoding="utf-8", errors="replace") as f:
        for r in csv.DictReader(f):
            point = r["checkpoint"] if r["checkpoint"] not in ("", "-", None) else point
            if not on and point != start:
                continue
            on = True
            if out and int(r["health"]) <= 0:
                break
            now = float(r["clock_ms"]) / 1000
            began = now if began is None else began
            out[int(r["tick"])] = (now - began, float(r["loc_x"]), float(r["loc_y"]), float(r["loc_z"]), int(float(r["view_pitch"])), int(float(r["view_yaw"])))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("play", type=Path)
    ap.add_argument("--from", dest="start", required=True)
    ap.add_argument("--every", type=int, default=6)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    at = ticks(a.play, a.start)
    if not at:
        sys.exit(f"{a.start} is not in the recording")
    first, ids, guards = min(at), {}, 0
    rows = {}
    with open(f"{a.play}.bots", encoding="utf-8", errors="replace") as f:
        for line in f:
            b = line.rstrip("\n").split("\t")
            if b[0] == "B" and len(b) > 28 and int(b[1]) in at and (int(b[1]) - first) % a.every == 0:
                rows.setdefault(int(b[1]), []).append(b)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        for tick in range(first, max(at) + 1, a.every):
            if tick not in at:
                continue
            t, *eye, pitch, yaw = at[tick]
            f.write(f"T\t{tick - first}\t{tick}\t{t:.3f}\t{eye[0]:.1f}\t{eye[1]:.1f}\t{eye[2]:.1f}\t{pitch & 65535}\t{yaw & 65535}\n")
            for b in rows.get(tick, ()):
                place = [float(v) for v in b[3:6]]
                seen = math.dist(place, eye) < UNIT_SEEN
                kind = b[2].rsplit("_", 1)[0]
                f.write("\t".join(map(str, ("A", tick - first, ids.setdefault(b[2], len(ids)), kind, b[2], 1 if b[28] == "1" else 0, int(seen), b[10],
                                            *b[3:6], 0, int(b[9]) & 65535, 0, *b[6:9], "-", b[23], "-"))) + "\n")
                guards += 1
    print(f"{len(ids)} policemen and helicopters, {guards} rows, {max(v[0] for v in at.values()):.0f} s")


if __name__ == "__main__":
    main()
