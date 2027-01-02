"""Cook the measured Tutorial_p.me1 LOD0/FLightMap2D subset into a local MEP1 pack."""
import argparse
import math
import os
import struct
import tempfile
from collections import Counter
from pathlib import Path

from me_audit import read_package
from me_unpack import blocks, check


class Cursor:
    def __init__(self, data, base=0):
        self.data = data
        self.base = base
        self.p = 0

    def take(self, count):
        start = self.p
        check(0 <= count <= len(self.data) - start, f"bad extent at {self.base + start}")
        self.p += count
        return self.data[start:self.p]

    def read(self, fmt):
        fmt = "<" + fmt
        return struct.unpack(fmt, self.take(struct.calcsize(fmt)))

    def u32(self):
        return self.read("I")[0]

    def bulk(self, stride):
        width, count = self.read("II")
        check(width == stride, f"unexpected bulk stride {width} at {self.base + self.p}")
        return self.take(count * stride)


def fields(pkg, export):
    r = Cursor(pkg.data[export.start:export.start + export.size], export.start)
    if export.flags & 0x0200000000000000:
        node, _, _, _, count = r.read("iiQII")
        r.take(count * 12 + (4 if node else 0))
    if pkg.class_name(export) == "StaticMeshComponent":
        r.take(4)
    r.take(4)  # NetIndex
    values = {}
    while True:
        name, number = r.read("II")
        name = pkg.names[name]
        if name == "None" and not number:
            return values, r
        typ, _, size, index = r.read("4I")
        typ = pkg.names[typ]
        if typ == "StructProperty":
            r.take(8)
        if typ == "BoolProperty":
            r.take(4)
        data = r.take(size)
        if not number and not index:
            values[name] = data


def scalar(values, name, default=0):
    return struct.unpack("<i", values[name])[0] if name in values else default


def mesh_lod0(pkg, export):
    f, r = fields(pkg, export)
    r.take(32)  # bounds, BodySetup
    r.bulk(32)
    r.bulk(8)
    version, lods, flags, count, size, offset = r.read("6I")
    check(version == 16 and 1 <= lods <= 3, "unexpected mesh revision")
    check(not flags and not size and not count and offset == r.base + r.p, "unexpected raw triangles")
    sections = []
    for _ in range(r.u32()):
        mat, _, _, _, first, faces, lo, hi, _, ranges = r.read("i9I")
        r.take(8 * ranges)
        sections.append((mat, first, faces, lo, hi))
    stride, stored = r.read("II")
    positions = r.bulk(12)
    channels, uv_stride, uv_count, full = r.read("4I")
    uv = r.bulk(uv_stride)
    check(1 <= channels <= 3 and full in (0, 1) and uv_stride == 12 + channels * (8 if full else 4),
          "bad UV layout")
    check(stride == 12 and len(positions) == stored * 12 and
          stored == uv_count and len(uv) == stored * uv_stride, "vertex stream mismatch")
    check(r.read("II") == (4, stored) and len(r.bulk(4)) == stored * 4, "bad auxiliary buffer")
    vertices = r.u32()
    indices = r.bulk(2)
    check(stored == 2 * vertices and 0 < vertices <= 65536, "bad render vertex count")
    check(len(indices) % 6 == 0, "partial triangle")
    index = struct.unpack(f"<{len(indices) // 2}H", indices)
    channel = scalar(f, "LightMapCoordinateIndex", -1)
    check(-1 <= channel < channels, "invalid explicit lightmap channel")
    out = bytearray(struct.pack("<4Ii", vertices, len(index), len(sections), channels, channel))
    covered = 0
    nonempty = 0
    for mat, first, faces, lo, hi in sections:
        end = first + faces * 3
        if faces:
            check(first == covered and end <= len(index), "section outside index buffer")
            check(lo <= min(index[first:end]) <= max(index[first:end]) <= hi < vertices,
                  "section outside vertex buffer")
            covered = end
            nonempty += 1
        else:
            check(first <= len(index), "empty section outside index buffer")
        out.extend(struct.pack("<iII", mat, first, faces))
    check(covered == len(index), "uncovered indices")
    # The second half is not referenced by any render section. Preserve all UV
    # channels; an absent LightMapCoordinateIndex is not a measured default.
    uv_fmt = f"<{2 * channels}{'f' if full else 'e'}"
    for i in range(vertices):
        xyz = struct.unpack_from("<3f", positions, i * 12)
        coords = struct.unpack_from(uv_fmt, uv, i * uv_stride + 12)
        check(all(map(math.isfinite, xyz + coords)), "non-finite vertex")
        out.extend(struct.pack("<3f", *xyz))
        out.extend(uv[i * uv_stride:i * uv_stride + 12])  # packed tangent basis and color
        out.extend(struct.pack(f"<{2 * channels}e", *coords))
    out.extend(indices)
    return out, vertices, len(index) // 3, nonempty


FORMATS = {"PF_DXT1": b"DXT1", "PF_DXT5": b"DXT5", "PF_A8R8G8B8": b"BGRA"}


def texture(pkg, export, sources, limit, counts):
    f, r = fields(pkg, export)
    fmt = FORMATS[pkg.names[struct.unpack("<II", f["Format"])[0]]]
    width, height = scalar(f, "SizeX"), scalar(f, "SizeY")
    check(r.read("3I") == (0, 0, 0), "unexpected texture source data")
    check(r.u32() == r.base + r.p, "texture source offset")
    mip_count = r.u32()
    check(1 <= mip_count <= 32, "bad mip count")
    result = None
    for level in range(mip_count):
        flags, size, stored, offset = r.read("4I")
        check(flags in (0, 17), f"unsupported mip flags {flags:#x}")
        if flags == 17:
            owner = export
            for _ in range(64):
                if not owner.outer:
                    break
                owner = pkg.at(owner.outer)
            check(not owner.outer and owner.name.lower() in sources, f"missing owner: {owner.name}")
            with sources[owner.name.lower()].open("rb") as fsrc:
                fsrc.seek(offset)
                check(stored <= 1 << 28, "oversize external mip")
                payload = b"".join(blocks(fsrc.read(stored), size))
            counts["external_lzo"] += 1
        else:
            check(offset == r.base + r.p and stored == size, "bad inline offset")
            payload = r.take(stored)
            counts["inline"] += 1
        w, h = r.read("II")
        block = 1 if fmt == b"BGRA" else 4
        expected = w * h * 4 if block == 1 else ((w + 3) // 4) * ((h + 3) // 4) * (8 if fmt == b"DXT1" else 16)
        check(w == max(block, width >> level) and h == max(block, height >> level)
              and expected == size == len(payload), "mip dimension/format mismatch")
        if result is None and (max(w, h) <= limit or level + 1 == mip_count):
            if max(w, h) > limit:
                counts["no_smaller_mip"] += 1
            result = struct.pack("<4sII", fmt, w, h) + bytes(payload)
    check(result is not None and r.p == len(r.data), "incomplete mip chain")
    return result


def binding(pkg, index, export, meshes, lights, counts):
    f, r = fields(pkg, export)
    lods = r.u32()
    if not lods:
        counts["no_lods"] += 1
        return None
    for _ in range(2):
        r.take(4 * r.u32())  # shadow references
    kind = r.u32()
    if kind != 2:
        counts[f"non_2d_type_{kind}"] += 1
        return None
    r.take(16 * r.u32())
    planes = []
    for _ in range(4):
        ref, x, y, z = r.read("i3f")
        check(ref in lights and all(map(math.isfinite, (x, y, z))), "invalid lightmap plane")
        planes.append((ref, x, y, z))
    coord = r.read("4f")
    check(all(map(math.isfinite, coord)), "invalid atlas transform")
    mesh = scalar(f, "StaticMesh")
    if "StaticMesh" not in f:
        template = pkg.at(export.archetype)
        check(pkg.class_name(template) == "StaticMeshComponent", "unexpected component template")
        mesh = scalar(fields(pkg, template)[0], "StaticMesh")
    check(mesh in meshes, "missing static mesh")
    actor = pkg.at(export.outer)
    check(pkg.class_name(actor) == "StaticMeshActor", "unsupported placement class")
    a, _ = fields(pkg, actor)
    check(scalar(a, "StaticMeshComponent") == index, "component backlink mismatch")
    counts["placed_triangles"] += meshes[mesh][0]
    counts["placed_sections"] += meshes[mesh][1]
    out = bytearray(struct.pack("<II", mesh, export.outer))
    out.extend(a["Location"])
    out.extend(a.get("Rotation", bytes(12)))
    out.extend(a.get("DrawScale", struct.pack("<f", 1)))
    out.extend(a.get("DrawScale3D", struct.pack("<3f", 1, 1, 1)))
    check(len(out) == 48, "placement layout mismatch")
    for plane in planes:
        out.extend(struct.pack("<i3f", *plane))
    out.extend(struct.pack("<4f", *coord))
    return out


def cook(root, target, limit):
    root, target = root.resolve(), target.resolve()
    check(limit >= 4, "mip target must be at least 4")
    check(target.suffix == ".mep" and not target.is_relative_to(root) and
          not target.is_relative_to(Path(__file__).resolve().parents[1]), "use an external .mep path")
    pkg = read_package(root / "Maps" / "SP00" / "Tutorial_p.me1")
    sources = {}
    for path in root.rglob("*"):
        if path.suffix.lower() == ".upk":
            key = path.stem.lower()
            sources[key] = None if key in sources else path
    sources = {k: v for k, v in sources.items() if v}
    meshes, lights, counts = {}, set(), Counter()
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as out:
        tmp = Path(out.name)
    try:
        with tmp.open("wb") as out:
            out.write(b"MEP1")

            def record(tag, index, body):
                out.write(struct.pack("<4sII", tag, index, len(body)))
                out.write(body)
                out.write(bytes(-len(body) % 4))
                counts[tag.decode()] += 1
                counts[tag.decode() + "_bytes"] += len(body)

            for index, export in enumerate(pkg.exports, 1):
                kind = pkg.class_name(export)
                if kind == "StaticMesh":
                    data, vertices, faces, sections = mesh_lod0(pkg, export)
                    meshes[index] = faces, sections
                    counts["vertices"] += vertices
                    counts["triangles"] += faces
                    record(b"MESH", index, data)
                elif kind in ("Texture2D", "LightMapTexture2D"):
                    light = kind == "LightMapTexture2D"
                    if light:
                        lights.add(index)
                    record(b"LMAP" if light else b"TEX2", index, texture(pkg, export, sources, limit, counts))
            for index, export in enumerate(pkg.exports, 1):
                if pkg.class_name(export) != "StaticMeshComponent":
                    continue
                data = binding(pkg, index, export, meshes, lights, counts)
                if data:
                    record(b"INST", index, data)
        check((counts["MESH"], counts["TEX2"], counts["LMAP"], counts["INST"]) == (187, 390, 76, 640),
              "unexpected Tutorial_p coverage")
        os.replace(tmp, target)
    finally:
        tmp.unlink(missing_ok=True)
    print(dict(counts))
    print(f"{target.name}: {target.stat().st_size} bytes, target mip dimension {limit}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cooked", type=Path)
    parser.add_argument("target", type=Path)
    parser.add_argument("--max-dim", type=int, default=256)
    args = parser.parse_args()
    cook(args.cooked, args.target, args.max_dim)
