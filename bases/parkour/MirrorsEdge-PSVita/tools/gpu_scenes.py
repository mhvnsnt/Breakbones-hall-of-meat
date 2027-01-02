#!/usr/bin/env python3
"""Read the times of the scenes that a play with gpu_measure.flag writes to ux0:data/MirrorsEdge/frames/*.gpu.

    python tools/gpu_scenes.py RUN.gpu              work of each scene: median, 9 of 10, most
    python tools/gpu_scenes.py --csv OUT.csv RUN.gpu   one line for each scene of each frame

Work of a scene = fragment end - the later of (fragment end of the scene before, its own vertex end). The vertex
work under the fragments of the scene before is not in it. The layout is that of src/vita/gpu_scenes.h.
"""
import argparse
import csv
import statistics
import struct

HEADER = struct.Struct("<4s5I64s40s512s")


def layout(most):
    """A GpuFrame with room for `most` scenes, filled up to 8 bytes."""
    plain = f"<Q2I{3 * most}II{most}BB"
    return struct.Struct(f"{plain}{-struct.calcsize(plain) % 8}x")


MOST = 16  # light_uber_240 replaces several scenes. Its name comes from the MEGS header.
FRAME = layout(MOST)
# Files of up to 25 December: 11 scenes with the fog counted in the scene after it, then 13, then 14 with the picture
# of the smoke or 15 with the second views. The names in the header say which scenes they are.
LAYOUTS = {layout(most).size: (layout(most), most) for most in (MOST, 15, 14, 13, 11)}
NEAR = 30  # microseconds: two ends seen together, so the first of them was seen too late


def text(raw):
    return raw.split(b"\0")[0].decode()


def read(path):
    """The chunks of one run. A frame holds begin, frame, made and its scenes in the order of their drawing."""
    with open(path, "rb") as source:
        data = source.read()
    chunks, at = [], 0
    while at < len(data):
        if len(data) - at < HEADER.size:
            raise ValueError(f"{path}: truncated header at {at}")
        magic, version, size, count, lost, kinds, scene, checkpoint, names = HEADER.unpack_from(data, at)
        if magic != b"MEGS" or version != 1 or size not in LAYOUTS or kinds > 32:
            raise ValueError(f"{path}: unsupported gpu record v{version} size {size} at {at}")
        record, most = LAYOUTS[size]
        names = [text(names[i * 16:i * 16 + 16]) for i in range(kinds)]
        at += HEADER.size
        if len(data) - at < count * size:
            raise ValueError(f"{path}: truncated records at {at}")
        frames = []
        for r in record.iter_unpack(data[at:at + count * size]):
            submit, vertex, fragment = (r[3 + k * most:3 + (k + 1) * most] for k in range(3))
            waited, ids, made = r[3 + 3 * most], r[4 + 3 * most:4 + 4 * most], r[-1]
            scenes = [dict(name=names[ids[k]], submit=submit[k], vertex=vertex[k], fragment=fragment[k],
                           vertex_waited=bool(waited >> k & 1), fragment_waited=bool(waited >> 16 + k & 1)) for k in range(made)]
            before = 0
            for s in scenes:
                s["work"] = max(0, s["fragment"] - max(before, s["vertex"]))
                before = s["fragment"]
            frames.append(dict(begin=r[0], frame=r[1], made=r[2], scenes=scenes))
        at += count * size
        chunks.append(dict(scene=text(scene), checkpoint=text(checkpoint), lost=lost, frames=frames))
    return chunks


def tenth(values):
    values = sorted(values)
    return values[min(len(values) - 1, len(values) * 9 // 10)]


def cut(frames):
    """Frames with a scene that had no room: its bit is in `made`, its times are nowhere."""
    return sum(bin(f["made"]).count("1") > len({s["name"] for s in f["scenes"]}) for f in frames)


def summary(frames):
    """(name, frames, median, 9 of 10, most, share not waited for), in ms, and the whole of the frame."""
    work, late = {}, {}
    for f in frames:
        for s in f["scenes"]:
            work.setdefault(s["name"], []).append(s["work"] / 1000)
            late[s["name"]] = late.get(s["name"], 0) + (not s["fragment_waited"])
        work.setdefault("all", []).append(sum(s["work"] for s in f["scenes"]) / 1000)
        late["all"] = late.get("all", 0) + any(b["fragment"] - a["fragment"] < NEAR for a, b in zip(f["scenes"], f["scenes"][1:]))
    return [(name, len(v), statistics.median(v), tenth(v), max(v), late[name] / len(v)) for name, v in work.items()]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="+")
    parser.add_argument("--csv")
    args = parser.parse_args()
    rows = []
    for path in args.files:
        for c in read(path):
            print(f"{path} {c['scene']} {c['checkpoint']}: {len(c['frames'])} frames, {c['lost']} lost, {cut(c['frames'])} without all scenes")
            for name, n, middle, most_of, most, late in summary(c["frames"]):
                print(f"   {name:16} {n:6} frames  median {middle:6.2f}  9 of 10 {most_of:6.2f}  most {most:6.2f} ms  seen late {100 * late:.1f} %")
            rows += [dict(file=path, begin=f["begin"], frame=f["frame"], **s) for f in c["frames"] for s in f["scenes"]]
    if args.csv and rows:
        with open(args.csv, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, list(rows[0]))
            w.writeheader()
            w.writerows(rows)


if __name__ == "__main__":
    main()
