#!/usr/bin/env python3
"""Read the frame records that the Vita build writes to ux0:data/MirrorsEdge/frames.

    python tools/frame_probe.py RUN.bin [RUN.bin ...]     summary per scene
    python tools/frame_probe.py --csv OUT.csv RUN.bin     every frame
    python tools/frame_probe.py --worst 20 RUN.bin        slowest frames, with position
    python tools/frame_probe.py --near 4745,7698,12824 RUN.bin   only the frames played there

Display stats use the matching .log beside the capture or one level above frames/.
Layout: src/vita/frame_probe.h. Paused frames are left out of the summary.
"""
import argparse
import csv
from pathlib import Path
import statistics
import struct
import sys

HEADER = struct.Struct("<4sIIII64s44s")
V1 = struct.Struct("<Q16I3fI2HI")
V2 = struct.Struct("<Q16I3fI2HI8I")
V3 = struct.Struct("<Q16I3fI2HI18I")
V4 = struct.Struct("<Q16I3fI2HI18I24H")
RECORD, VERSION = struct.Struct("<Q16I3fI2HI18I24HI2H"), 5
TIMERS = "path walk destination factory mesh music view bound full lane_wait".split()
SNAPSHOT = "bindings player guards props weapons hud logging".split()
FIELDS = ("start interval tick join snapshot world anim script collision kismet audio skin prepare wait draw "
          "gpu_vertex gpu_fragment x y z triangles draws flags frame").split() + SNAPSHOT + ["skinned_vertices"] + TIMERS
# perf::RootPhase, each without the phases inside it. own_world: actors that are no pawns.
OWN = ["own_" + name for name in ("world script audio anim collision kismet particle ui fight streaming pawn move "
                                  "special sight focus aim state player manager pose").split()]
FIELDS += OWN + [f"unused_{i}" for i in range(24 - len(OWN))] + "particles sprites covered".split()  # covered: hundredths of a screen
OWN_CAP = 2 * 0xffff  # a phase at this value lasted at least that long
PAUSED, REPLAY, BOUND_MISS, NO_PARTICLES = 1, 2, 4, 8
NEW_COLOURS, NEW_LIGHT_TABLE, GPU_WAIT = 16, 32, 64
BODY_SHIFT = 8
STAGES = "tick world anim script collision kismet audio join snapshot skin prepare wait draw gpu_vertex gpu_fragment".split()
BUDGET_US = 1e6 / 30
# Vsync waits put a steady 30 FPS frame a few microseconds either side of the budget.
LATE_US = BUDGET_US + 1000


def read(path):
    """The chunks of one run: one per scene, more when the pause menu opened."""
    with open(path, "rb") as source:
        data = source.read()
    chunks, at = [], 0
    while at < len(data):
        if len(data) - at < HEADER.size:
            raise ValueError(f"{path}: truncated header at {at}")
        magic, version, size, count, lost, scene, checkpoint = HEADER.unpack_from(data, at)
        layout = {1: V1, 2: V2, 3: V3, 4: V4, 5: RECORD}.get(version)
        if magic != b"MEFP" or not layout or size != layout.size:
            raise ValueError(f"{path}: unsupported frame record v{version} size {size} at {at}")
        at += HEADER.size
        if len(data) - at < count * size:
            raise ValueError(f"{path}: truncated records at {at}")
        rows = [dict(zip(FIELDS, r)) for r in layout.iter_unpack(data[at:at + count * size])]
        for r in rows:
            for name in OWN:
                if name in r:
                    r[name] *= 2
            r["capped"] = " ".join(name for name in OWN if r.get(name) == OWN_CAP)
        at += count * size
        chunks.append(dict(scene=scene.split(b"\0")[0].decode(), checkpoint=checkpoint.split(b"\0")[0].decode(),
                           lost=lost, rows=rows))
    return chunks


def cadence(lines):
    """Count complete display intervals, never bridging a gap or scene reset."""
    previous = None
    frames = missed = lost = elapsed = 0
    for line in lines:
        if not line.startswith("render cadence "):
            continue
        for token in line.split()[2:]:
            try:
                frame, blank, time = map(int, token.split(","))
            except ValueError:
                previous = None
                continue
            if previous and frame == previous[0] + 1 and blank > previous[1] and time > previous[2]:
                frames += 1
                elapsed += time - previous[2]
                extra = blank - previous[1] - 2
                if extra > 0:
                    missed += 1
                    lost += extra
            previous = frame, blank, time
    if frames:
        return dict(frames=frames, missed=missed, percent=100 * missed / frames,
                    lost=lost, fps=1e6 * frames / elapsed)


def percentile(values, p):
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * p / 100))]


def played(rows):
    return [r for r in rows if r["interval"] and not r["flags"] & PAUSED]


def bodies(row):
    """NPC bodies drawn. Files older than the count: from the vertices of a SWAT guard and rifle."""
    return row["flags"] >> BODY_SHIFT or max(0, round((row.get("skinned_vertices", 0) - 7157) / 14201))


def by_bodies(rows):
    """Render thread in ms by number of bodies: frames, skin + list, its work with the draw, over 33 ms."""
    groups = {}
    for r in rows:
        groups.setdefault(bodies(r), []).append(r)
    out = []
    for n, group in sorted(groups.items()):
        lists = [(r["skin"] + r["prepare"]) / 1000 for r in group]
        work = [(r["skin"] + r["prepare"] + r["draw"]) / 1000 for r in group]
        out.append(dict(bodies=n, frames=len(group), skin_list=statistics.median(lists),
                        skin_list_p90=percentile(lists, 90), work=statistics.median(work),
                        work_p90=percentile(work, 90), over=100 * sum(w > 33.3 for w in work) / len(work)))
    return out


def near(rows, place, radius):
    return [r for r in rows if all(abs(r[a] - p) <= radius for a, p in zip("xyz", place))]


def windows(run):
    """The frames of a route by place and by zone: {"Office": rows, "zone 2": rows}. Paused frames are in it.

    RUN holds frames.bin and flight.tsv. The n-th record of the run is the n-th frame of the route, also in the
    builds that open a new chunk in each zone; the table has a row where the place or the zone changes.
    """
    run = Path(run)
    chunks = read(run / "frames.bin")
    if any(c["lost"] for c in chunks):
        raise ValueError(f"{run}: the record lost its oldest frames")
    rows = [r for c in chunks for r in c["rows"]]
    with (run / "flight.tsv").open(encoding="utf-8", newline="") as source:
        table = [t for t in csv.DictReader(source, delimiter="\t") if t.get("checkpoint")]
    out = {}
    for here, after in zip(table, table[1:] + [None]):
        part = rows[int(here["frame"]):int(after["frame"]) if after else None]
        for name in (here["checkpoint"], "zone " + here["zone"]):
            out.setdefault(name, []).extend(part)
    return out


def particle_cost(rows):
    """What the particles cost. The GPU part needs particle_gpu.flag, which draws one frame of 32 without them."""
    drawn = [r for r in rows if r.get("sprites")]
    if not drawn:
        return None
    out = dict(frames=len(drawn), cpu_ms=statistics.fmean(r["particles"] for r in rows) / 1000,
               cpu_worst_ms=max(r["particles"] for r in rows) / 1000,
               screens=statistics.fmean(r["covered"] for r in drawn) / 100, screens_worst=max(r["covered"] for r in drawn) / 100)
    pairs = []
    for before, without, after in zip(rows, rows[1:], rows[2:]):
        if (without["flags"] & NO_PARTICLES and without["sprites"] and before["frame"] + 2 == after["frame"]
                and all(r["gpu_fragment"] for r in (before, without, after))):
            pairs.append(((before["gpu_fragment"] + after["gpu_fragment"]) / 2 - without["gpu_fragment"], without["covered"] / 100))
    if pairs:
        screens = sum(c for _, c in pairs)
        out.update(gpu_samples=len(pairs), gpu_ms=statistics.fmean(g for g, _ in pairs) / 1000,
                   gpu_ms_per_screen=sum(g for g, _ in pairs) / 1000 / screens if screens else None)
    return out


def post_updates(rows):
    # wait contains HUD and menu work as well. GPU_WAIT isolates a finish
    # taking at least 1 ms. The current frame's tables change after it.
    colours = light = waits = after = 0
    prev = None
    for r in rows:
        flags = r["flags"]
        colours += bool(flags & NEW_COLOURS)
        light += bool(flags & NEW_LIGHT_TABLE)
        if flags & GPU_WAIT:
            waits += 1
            if prev and prev["frame"] + 1 == r["frame"] and prev["flags"] & (NEW_COLOURS | NEW_LIGHT_TABLE):
                after += 1
        prev = r
    return colours, light, waits, after


def summary(rows):
    intervals = [r["interval"] for r in rows]
    out = dict(frames=len(rows), fps=1e6 * len(rows) / sum(intervals),
               late=100 * sum(i > LATE_US for i in intervals) / len(rows))
    for name, p in (("p50", 50), ("p95", 95), ("p99", 99)):
        out[name] = percentile(intervals, p) / 1000
    out["max"] = max(intervals) / 1000
    out["stages"] = {s: statistics.fmean(r[s] for r in rows) / 1000 for s in STAGES}
    for name in SNAPSHOT + TIMERS:
        values = [r[name] for r in rows if name in r]
        if values:
            out["stages"][name] = statistics.fmean(values) / 1000
    out["own"] = {n[4:]: statistics.fmean(r[n] for r in rows) / 1000 for n in OWN if all(n in r for r in rows)}
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="+")
    parser.add_argument("--csv")
    parser.add_argument("--worst", type=int, default=0)
    parser.add_argument("--near", help="X,Y,Z of the pawn")
    parser.add_argument("--radius", type=float, default=150)
    args = parser.parse_args()
    table = []
    for path in args.files:
        scenes = {}
        for c in read(path):
            scenes.setdefault((c["scene"], c["checkpoint"]), []).extend(c["rows"])
            if c["lost"]:
                print(f"{path}: {c['lost']} older frames were lost")
        for (scene, checkpoint), rows in scenes.items():
            table += [dict(file=path, scene=scene, checkpoint=checkpoint, **r) for r in rows]
            rows = played(rows)
            if args.near:
                rows = near(rows, [float(v) for v in args.near.split(",")], args.radius)
            if not rows:
                continue
            s = summary(rows)
            print(f"{path} {scene} {checkpoint}: {s['frames']} frames {s['fps']:.2f} FPS, late {s['late']:.1f} %, "
                  f"ms p50 {s['p50']:.1f} p95 {s['p95']:.1f} p99 {s['p99']:.1f} max {s['max']:.1f}")
            print("   mean ms " + " ".join(f"{k} {v:.2f}" for k, v in s["stages"].items()))
            colours, light, waits, after = post_updates(rows)
            if colours or light or waits:
                print(f"   colour updates {colours}, light updates {light}, GPU waits >=1 ms {waits}, "
                      f"of which {after} follow a table update")
            if s["own"]:
                print("   own ms " + " ".join(f"{k} {v:.2f}" for k, v in sorted(s["own"].items(), key=lambda x: -x[1])
                                              if v >= .005) + f" (tick {s['stages']['tick']:.2f})")
            for r in rows:
                if r["capped"]:
                    print(f"   frame {r['frame']}: {r['capped']} at the {OWN_CAP / 1000:.1f} ms that the file can hold, the real time is longer")
            probes = [r for r in rows if "bound" in r]
            if probes:
                print(f"   sync_bound misses {sum(bool(r['flags'] & BOUND_MISS) for r in probes)}")
            cost = particle_cost(rows)
            if cost:
                print("   particles " + " ".join(f"{k}={v:.2f}" if isinstance(v, float) else f"{k}={v}" for k, v in cost.items()))
            counts = [r["skinned_vertices"] for r in rows if "skinned_vertices" in r]
            if counts:
                print(f"   skinned vertices mean {statistics.fmean(counts):.0f} peak {max(counts)}")
            for g in by_bodies(rows):
                print(f"   {g['bodies']} bodies: {g['frames']} frames, skin+list {g['skin_list']:.2f} ms "
                      f"(p90 {g['skin_list_p90']:.2f}), with draw {g['work']:.2f} (p90 {g['work_p90']:.2f}), "
                      f"over 33 ms {g['over']:.1f} %")
            for r in sorted(rows, key=lambda r: -r["interval"])[:args.worst]:
                print(f"   {r['interval'] / 1000:7.1f} ms frame {r['frame']} at {r['x']:.0f},{r['y']:.0f},{r['z']:.0f} "
                      + " ".join(f"{k} {r[k] / 1000:.1f}" for k in STAGES + SNAPSHOT + TIMERS if r.get(k, 0) >= 1000)
                      + "".join(f" {k} {'>=' if k in r['capped'].split() else ''}{r[k] / 1000:.1f}"
                                for k in OWN if r.get(k, 0) >= 5000) + f" draws {r['draws']}")
        log = Path(path).with_suffix(".log")
        if not log.exists() and log.parent.name == "frames":
            log = log.parent.parent / log.name
        if log.is_file():
            with log.open(encoding="utf-8", errors="replace") as f:
                display = cadence(f)
            if display:
                print(f"   display {display['fps']:.2f} FPS, shown > 2 vblanks "
                      f"{display['missed']}/{display['frames']} ({display['percent']:.2f} %), "
                      f"vblanks lost {display['lost']}")
    if args.csv:
        with open(args.csv, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, ["file", "scene", "checkpoint", *FIELDS, "capped"])
            w.writeheader()
            w.writerows(table)


if __name__ == "__main__":
    sys.exit(main())
