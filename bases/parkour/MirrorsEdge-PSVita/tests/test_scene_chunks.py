"""Compare a chapter's cooked sublevel chunks against every staged restore."""
import argparse
import array
import csv
from functools import lru_cache
import math
from pathlib import Path
import struct


def check(ok, where):
    if not ok:
        raise ValueError(where)


class Scene:
    def __init__(self, path, textures):
        self.textures = textures
        self.raw = path.read_bytes()
        self.h = h = struct.unpack_from("<24I", self.raw)
        check(self.raw[:4] == b"VSC1" and h[1] & 65535 == 3, path)
        self.names = [self.name(self.u32(h[18] + 4*i)) for i in range(h[7])]
        lod = Path(str(path) + ".vsl").read_bytes()
        check(lod[:4] in (b"VSL1", b"VSL2"), path)
        levels, groups, clusters, count = struct.unpack_from("<4I", lod, 40)
        pos = 56
        for _ in range(levels):
            pos += 4 + struct.unpack_from("<I", lod, pos)[0]
        pos += groups * 4
        self.lods = [[] for _ in range(h[5])]
        for i in range(clusters):
            at = pos + 72*i
            draw = struct.unpack_from("<I", lod, at)[0]
            self.lods[draw].append(lod[at+12:at+72])
        self.relative = lod[:4] == b"VSL2"
        self.indices = array.array("H" if self.relative else "I", lod[pos+72*clusters:])
        check(len(self.indices) == count, path)

    def u32(self, at):
        return struct.unpack_from("<I", self.raw, at)[0]

    def name(self, offset):
        at = self.h[19] + offset
        return self.raw[at:self.raw.index(0, at)].decode()

    def draw(self, i):
        h = self.h
        first, n, base, size, mat, flags, light, bind = struct.unpack_from(
            "<4IiIiI", self.raw, h[16] + 32*i)
        v = h[14] + base * 24
        ix = h[15] + first * 2
        vertices = self.raw[v:v+24*size]
        material = binding = chart = None
        if mat >= 0:
            t, bits, name, color = struct.unpack_from("<iII12s", self.raw, h[17] + mat*24)
            actor = None
            if h[2] & 64 and bits & 64:
                actor = self.name(name + len(self.name(name).encode()) + 1)
            material = (bits, self.name(name), color, actor, self.names[t] if t >= 0 else None)
        if bind:
            a, b, c, pose = struct.unpack_from("<III64s", self.raw, h[23] + 4 + 76*(bind-1))
            binding = (self.name(a), self.name(b), self.name(c), pose)
        if light >= 0:
            off = h[22] + 56*light
            path = self.textures / self.names[self.u32(off)]
            sx, sy, bx, by, mode, name = struct.unpack_from("<4fII", self.raw, off+32)
            w, height, data = atlas(path)
            # Restore continuous coordinates in texels and compare the entire
            # bilinear footprint, including interiors between sampled vertices.
            sx, sy, bx, by = sx*w, sy*height, bx*w, by*height
            us, vs = zip(*struct.iter_unpack("<20xee", vertices))
            x0, x1 = extent(us, sx, bx)
            y0, y1 = extent(vs, sy, by)
            check(0 <= x0 < x1 <= w and 0 <= y0 < y1 <= height, (path, i))
            samples = b"".join(data[(y*w+x0)*4:(y*w+x1)*4] for y in range(y0, y1))
            chart = (self.name(name), mode, self.raw[off+4:off+32], sx, sy,
                     bx-x0, by-y0, x1-x0, y1-y0, samples)
        return (flags, vertices, self.raw[ix:ix+n*2], material, binding, chart), base

    def triangles(self, draw, base, lod):
        if self.relative:
            base = 0
        for row in self.lods[draw]:
            first, count, error = struct.unpack_from("<II4s", row, 24 + lod*12)
            yield row[:24], error, array.array("H", (v-base for v in self.indices[first:first+count]))


def extent(uv, scale, bias):
    a, b = sorted((min(uv)*scale+bias, max(uv)*scale+bias))
    return math.floor(a-.5), math.floor(b-.5)+2


@lru_cache(maxsize=32)
def atlas(path):
    raw = path.read_bytes()
    w, h, levels, names = struct.unpack_from("<4H", raw, 8)
    start, size = struct.unpack_from("<II", raw, 24+names)
    check(levels == 1 and size == w*h*4, path)
    return w, h, memoryview(raw)[start:start+size]


def compare(stage, chunks, stem):
    total = changes = 0
    for folder in sorted(stage.glob("E[0-9]*")):
        zone = folder / "scene"
        src = Scene(zone / (stem + ".vsc"), stage / "textures")
        levels = (folder / "zone.levels").read_text().splitlines()
        owners = {key: [] for key in levels}
        with (zone / "source-map.csv").open(newline="") as file:
            for i, row in enumerate(csv.DictReader(file)):
                owners[row["level"]].append(i)
        check(sum(map(len, owners.values())) == src.h[5], zone)
        for key, draws in owners.items():
            path = chunks / (key + ".vsc")
            check(bool(draws) == path.exists(), path)
            if not draws:
                continue
            dst = Scene(path, chunks / "textures")
            check(dst.h[5] == len(draws) and dst.h[2] == src.h[2], path)
            for local, i in enumerate(draws):
                before, a = src.draw(i)
                after, b = dst.draw(local)
                for field, x, y in zip(("flags", "vertices", "indices", "material", "binding",
                                        "lightmap"), before, after):
                    check(x == y, (folder.name, key, i, field))
                total += 1
                for lod in range(3):
                    x = list(src.triangles(i, a, lod))
                    y = list(dst.triangles(local, b, lod))
                    if x != y:
                        check(lod != 0, (folder.name, key, i, "LOD0"))
                        print(folder.name, key, i, "LOD" + str(lod),
                              sum(len(c[2]) for c in x), sum(len(c[2]) for c in y))
                        changes += 1
    check(total > 0, "no draws")
    print(total, "draws checked,", changes, "changed LOD rows")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("chunks", type=Path)
    parser.add_argument("stem")
    args = parser.parse_args()
    compare(args.stage, args.chunks, args.stem)
