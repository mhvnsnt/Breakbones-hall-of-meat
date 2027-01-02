"""Independent MEP1 readback and optional host geometry diagnostic (NumPy, Pillow)."""
import argparse
import hashlib
import struct
from collections import Counter
from pathlib import Path

import numpy as np
from PIL import Image


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_mesh(data):
    n, ni, ns, channels, lm = struct.unpack_from("<4Ii", data)
    start = 20 + 12 * ns
    stride = 24 + 4 * channels
    end = start + n * stride
    require(n and ni % 3 == 0 and 1 <= channels <= 3 and -1 <= lm < channels and
            end + ni * 2 == len(data), "mesh extent")
    spans = sorted((first, first + count * 3) for _, first, count in
                   struct.iter_unpack("<iII", data[20:start]) if count)
    cursor = 0
    for first, last in spans:
        require(first == cursor, "section gap or overlap")
        cursor = last
    require(cursor == ni, "incomplete mesh")
    xyz = np.ndarray((n, 3), "<f4", data, start, (stride, 4))
    uv = np.ndarray((n, channels, 2), "<f2", data, start + 24, (stride, 4, 2))
    tri = np.frombuffer(data[end:], "<u2").reshape(-1, 3)
    require(np.isfinite(xyz).all() and np.isfinite(uv).all() and (tri < n).all(), "vertex data")
    return xyz, tri, len(spans), lm


def read_texture(data):
    fmt, w, h = struct.unpack_from("<4sII", data)
    require(0 < w <= 8192 and 0 < h <= 8192, "image extent")
    if fmt == b"BGRA":
        require(len(data) == 12 + w * h * 4, "BGRA size")
        return Image.frombytes("RGBA", (w, h), data[12:], "raw", "BGRA")
    codec = {b"DXT1": 1, b"DXT5": 3}[fmt]
    require(len(data) == 12 + ((w + 3) // 4) * ((h + 3) // 4) * (8 if codec == 1 else 16),
            "BC size")
    return Image.frombytes("RGBA", (w, h), data[12:], "bcn", codec)


def placed(data, meshes, lights):
    require(len(data) == 128, "instance size")
    mesh, _, *values = struct.unpack_from("<II3f3i4f", data)
    xyz, tri, sections, lm = meshes[mesh]
    for plane, x, y, z in struct.iter_unpack("<I3f", data[48:112]):
        require(plane in lights and np.isfinite([x, y, z]).all(), "bad plane")
    require(np.isfinite(struct.unpack_from("<4f", data, 112)).all(), "bad atlas coordinates")
    # Row-vector convention from src/core/ue_math.h:rot_axes.
    angles = np.asarray(values[3:6]) * (np.pi / 32768)
    sp, sy, sr = np.sin(angles)
    cp, cy, cr = np.cos(angles)
    axes = np.array([[cp * cy, cp * sy, sp],
                     [sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp],
                     [-cr * sp * cy - sr * sy, cy * sr - cr * sp * sy, cr * cp]])
    vertices = (xyz * values[6] * np.asarray(values[7:10])) @ axes + values[:3]
    require(np.isfinite(vertices).all(), "bad transform")
    return vertices[tri], sections, lm


def project(faces, path, rooftop):
    """Orthographic depth test, flat normals only; no assumed Beast shader."""
    require(path.suffix.lower() == ".png" and not path.resolve().is_relative_to(
            Path(__file__).resolve().parents[1]), "write PNG outside the repository")
    width, height = 1920, 1088
    view = np.array([0.53, -0.75, 0.56])
    view /= np.linalg.norm(view)
    right = np.cross(view, [0, 0, 1])
    right /= np.linalg.norm(right)
    basis = np.array([right, np.cross(right, view), view])
    if rooftop:
        # Diagnostic cutaway: fit the central roofs, excluding foreground towers.
        points = (faces - [-2400, -3700, 4300]) @ basis.T
        keep = (points[:, :, 2].max(axis=1) < 4800) & (faces[:, :, 2].max(axis=1) < 7200)
        faces, points = faces[keep], points[keep]
        scale = width / 6500
    else:
        points = faces @ basis.T
        lo, hi = np.percentile(points[:, :, :2], [2, 98], axis=(0, 1))
        scale = 0.96 * min(np.array([width, height]) / (hi - lo))
        points[:, :, :2] -= (lo + hi) / 2
    points[:, :, :2] = points[:, :, :2] * [scale, -scale] + [width / 2, height / 2]
    normals = np.cross(faces[:, 1] - faces[:, 0], faces[:, 2] - faces[:, 0])
    light = np.abs(normals @ [0.22, -0.45, 0.86]) / np.maximum(np.linalg.norm(normals, axis=1), 1e-12)
    colors = np.uint8([64, 80, 91] + light[:, None] * [184, 169, 159])
    image = np.full((height, width, 3), [178, 207, 224], dtype=np.uint8)
    depth = np.full((height, width), -np.inf)
    low = np.maximum(0, np.ceil(points[:, :, :2].min(axis=1))).astype(int)
    high = np.minimum([width - 1, height - 1], np.floor(points[:, :, :2].max(axis=1))).astype(int)
    for i in np.flatnonzero((low <= high).all(axis=1)):
        a, b, c = points[i]
        u, v = b - a, c - a
        det = u[0] * v[1] - v[0] * u[1]
        if abs(det) < 1e-8:
            continue
        x0, y0 = low[i]
        x1, y1 = high[i] + 1
        x = np.arange(x0, x1) - a[0]
        y = np.arange(y0, y1)[:, None] - a[1]
        s = (x * v[1] - y * v[0]) / det
        t = (y * u[0] - x * u[1]) / det
        z = a[2] + s * u[2] + t * v[2]
        region = depth[y0:y1, x0:x1]
        mask = (s >= 0) & (t >= 0) & (s + t <= 1) & (z > region)
        region[mask] = z[mask]
        image[y0:y1, x0:x1][mask] = colors[i]
    require(np.isfinite(depth).any(), "empty projection")
    Image.fromarray(image).resize((960, 544), Image.Resampling.LANCZOS).save(path)
    print("CPU geometry coverage:", np.isfinite(depth).sum(), "samples")


def verify(path, preview, rooftop=False):
    raw = path.read_bytes()
    require(raw[:4] == b"MEP1", "wrong magic")
    pos = 4
    counts = Counter()
    keys, lights, meshes, instances = set(), set(), {}, []
    pixels = hashlib.sha256()
    while pos < len(raw):
        kind, key, size = struct.unpack_from("<4sII", raw, pos)
        pos += 12
        require(key and key not in keys and pos + size <= len(raw), "bad record")
        keys.add(key)
        data = raw[pos:pos + size]
        pos += size + (-size % 4)
        counts[kind.decode()] += 1
        if kind == b"MESH":
            meshes[key] = read_mesh(data)
        elif kind in (b"TEX2", b"LMAP"):
            rgba = read_texture(data)
            pixels.update(rgba.tobytes())
            if kind == b"LMAP":
                lights.add(key)
        elif kind == b"INST":
            instances.append(data)
        else:
            raise ValueError("unknown record")
    require(pos == len(raw) and counts == {"MESH": 187, "LMAP": 76, "TEX2": 390, "INST": 640},
            "incomplete Tutorial_p pack")
    faces = []
    for data in instances:
        tri, sections, channel = placed(data, meshes, lights)
        faces.append(tri)
        counts["placed_sections"] += sections
        counts["explicit_uv"] += channel >= 0
    faces = np.concatenate(faces)
    print(dict(counts), "placed triangles:", len(faces), "decoded RGBA SHA256:", pixels.hexdigest())
    if preview:
        project(faces, preview, rooftop)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pack", type=Path)
    parser.add_argument("--preview", type=Path)
    parser.add_argument("--rooftop", action="store_true", help="use a close cutaway of the roofs")
    args = parser.parse_args()
    verify(args.pack, args.preview, args.rooftop)
