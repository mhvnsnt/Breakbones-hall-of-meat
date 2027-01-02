"""Bake an external MEP1 pack into a draw stream and a rooftop collision grid."""
import argparse
import os
import struct
import tempfile
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from me_audit import read_package
from me_check_scene import placed, read_mesh, read_texture, require
from me_scene import fields


def records(path):
    raw = memoryview(path.read_bytes())
    require(raw[:4] == b"MEP1", "expected MEP1")
    p = 4
    while p < len(raw):
        tag, key, size = struct.unpack_from("<4sII", raw, p)
        p += 12
        require(p + size <= len(raw), "short record")
        yield tag, key, raw[p:p + size]
        p += size + (-size % 4)
    require(p == len(raw), "record alignment")


def diffuse_ids(pkg, textures, materials):
    # Material graphs are not executed. Prefer a named diffuse map over
    # normals, masks or an arbitrary first object in ReferencedTextures.
    result = {}
    for mat in materials:
        if mat <= 0:
            continue
        export = pkg.at(mat)
        require(pkg.class_name(export) in ("Material", "MaterialInstanceConstant"), "material type")
        refs = fields(pkg, export)[0].get("ReferencedTextures", bytes(4))
        require(len(refs) == 4 + 4 * struct.unpack_from("<I", refs)[0], "texture references")
        for key, in struct.iter_unpack("<i", refs[4:]):
            if key in textures and pkg.at(key).name.upper().endswith(("_D", "_DA")):
                result[mat] = key
                break
    return result


def vertex_stream(data, mesh, raw, lights):
    xyz, indices, _, lm = mesh
    n, _, sections, channels = struct.unpack_from("<4I", raw)
    uv = np.ndarray((n, channels, 2), "<f2", raw, 20 + 12 * sections + 24,
                    (24 + 4 * channels, 4, 2)).astype(float)
    faces, _, _ = placed(data, {struct.unpack_from("<I", data)[0]: mesh}, lights)
    normal = np.cross(faces[:, 1] - faces[:, 0], faces[:, 2] - faces[:, 0])
    normal /= np.maximum(1e-6, np.linalg.norm(normal, axis=1))[:, None]
    sun = np.abs(normal @ [0.38, -0.32, 0.865])
    # Approximation: sample directional coefficients at vertices. Plane 3
    # is 1x1 in this pack. The last UV set is a fallback, not a UE default.
    scale, bias = np.array(struct.unpack_from("<4f", data, 112)).reshape(2, 2)
    coords = uv[:, lm] * scale + bias
    energy = np.zeros((len(xyz), 3))
    for key, r, g, b in struct.iter_unpack("<I3f", data[48:96]):
        img = lights[key]
        x, y = (np.clip(coords, 0, 0.999999) * img.shape[1::-1]).astype(int).T
        energy += (img[y, x, :3] / 255.0) ** 2 * [r, g, b]
    light = np.sqrt(np.clip(energy / 3, 0, 1))
    shade = (0.52 + 0.27 * sun[:, None, None] + 0.44 * light[indices])
    shade *= [0.96, 1.0, 1.065]
    stream = np.empty((indices.size, 6), "<f4")
    stream[:, :3] = faces.reshape(-1, 3)
    stream[:, 3:5] = uv[indices.ravel(), 0]
    rgba = stream.view("u1")[:, 20:]
    rgba[:, :3] = np.clip(shade.reshape(-1, 3) * 255, 0, 255)
    rgba[:, 3] = 255
    return stream, faces


def rasterize(faces):
    """Topmost surface only. Keep thin rails; interpolate steep ramps per cell."""
    origin = (-5600, -9000)
    cell = 10
    grid = Image.new("F", (960, 900), -10000)
    draw = ImageDraw.Draw(grid)
    low, high = faces.min(axis=1), faces.max(axis=1)
    keep = ((high[:, 2] > 2900) & (low[:, 2] < 6000) &
            (low[:, 0] < 4000) & (low[:, 1] < 0) & (high[:, :2] >= origin).all(axis=1))
    ramps = []
    for i in np.argsort(high[:, 2]):
        if not keep[i]:
            continue
        tri = faces[i]
        xy = (tri[:, :2] - origin) / cell
        u, v = xy[1] - xy[0], xy[2] - xy[0]
        det = u[0] * v[1] - u[1] * v[0]
        if high[i, 2] - low[i, 2] > cell and abs(det) > 1:
            ramps.append((xy, tri[:, 2], u, v, det))
        else:
            draw.polygon(xy.ravel().tolist(), fill=float(high[i, 2]))
    height = np.array(grid, dtype="<f4")
    for xy, z, u, v, det in ramps:
        x0, y0 = np.maximum(0, np.floor(xy.min(0)).astype(int))
        x1, y1 = np.minimum(grid.size, np.ceil(xy.max(0)).astype(int) + 1)
        if x1 <= x0 or y1 <= y0:
            continue
        dy, dx = np.ogrid[y0:y1, x0:x1]
        dx, dy = dx + 0.5 - xy[0, 0], dy + 0.5 - xy[0, 1]
        a = (dx * v[1] - dy * v[0]) / det
        b = (dy * u[0] - dx * u[1]) / det
        inside = (a >= 0) & (b >= 0) & (a + b <= 1)
        block = height[y0:y1, x0:x1]
        np.maximum(block, z[0] + a * (z[1] - z[0]) + b * (z[2] - z[0]), out=block, where=inside)
    return struct.pack("<II3f", *grid.size, *origin, cell) + height.tobytes()


def cook(source, package, target):
    require(target.suffix == ".mep" and target.resolve() != source.resolve() and
            not target.resolve().is_relative_to(Path(__file__).resolve().parents[1]),
            "choose a new .mep outside the repository")
    meshes, sections, lights, textures, instances = {}, {}, {}, {}, []
    for tag, key, data in records(source):
        if tag == b"MESH":
            meshes[key] = read_mesh(data), data
            count = struct.unpack_from("<I", data, 8)[0]
            sections[key] = list(struct.iter_unpack("<iII", data[20:20 + count * 12]))
        elif tag == b"LMAP":
            lights[key] = np.asarray(read_texture(data))
        elif tag == b"TEX2":
            textures[key] = data
        elif tag == b"INST":
            instances.append((key, data))
    require(len(instances) == 640 and len(meshes) == 187, "expected Tutorial_p")
    pkg = read_package(package)
    materials = {m for parts in sections.values() for m, _, count in parts if count}
    diffuse = diffuse_ids(pkg, textures, materials)
    draws = defaultdict(list)
    faces = []
    mapped = 0
    for key, data in instances:
        model, actor = struct.unpack_from("<II", data)
        require(pkg.at(key).outer == actor and pkg.class_name(pkg.at(model)) == "StaticMesh",
                "package does not match MEP1")
        stream, tris = vertex_stream(data, *meshes[model], lights)
        faces.append(tris)
        for mat, first, count in sections[model]:
            if count:
                mapped += int(mat in diffuse)
                draws[diffuse.get(mat, 0)].append(stream[first:first + 3 * count])
    pkg.data.release()
    grid = rasterize(np.concatenate(faces))
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as out:
        tmp = Path(out.name)
    try:
        with tmp.open("wb") as out:
            out.write(b"MRR1" + grid + struct.pack("<I", len(draws)))
            for key, parts in sorted(draws.items()):
                image = read_texture(textures[key]) if key else Image.new("RGBA", (8, 8), "white")
                image.putalpha(255)
                out.write(struct.pack("<3I", *image.size, sum(map(len, parts))))
                out.write(image.tobytes())
                for part in parts:
                    out.write(part.tobytes())
        os.replace(tmp, target)
    finally:
        tmp.unlink(missing_ok=True)
    print(f"{sum(map(len, faces))} triangles, {mapped}/{sum(map(len, draws.values()))} "
          f"sections with diffuse candidates, {len(draws)} streams, {target.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("package", type=Path, help="expanded Tutorial_p.upk")
    parser.add_argument("target", type=Path)
    opts = parser.parse_args()
    cook(opts.source, opts.package, opts.target)
