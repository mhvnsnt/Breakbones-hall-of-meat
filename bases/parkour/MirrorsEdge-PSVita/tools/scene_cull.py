#!/usr/bin/env python3
"""Frustum and cooked-distance census for a converted .vsc scene.

Reads the per-section CSV written by `amr_meshes --census` and one or more
camera points, and reports triangles and draws for: all loaded sections,
frustum-culled sections (90 deg horizontal, 960x544, near 16, far 20000), and
frustum + cooked PrimitiveComponent.CullDistance. A section is culled when its
world-space AABB is fully outside one frustum plane; draws are the distinct
batching slots that survive (the same key the converter uses).

    scene_cull.py <scene.vsc> <census.csv> [--view X,Y,Z,YAW[,PITCH]]...

YAW is in radians (UE3 world axes: X forward, Y right, Z up). The triangle
counts are the converted scene's drawn sections, not every cooked triangle:
sections with no resolvable material are already absent (see the converter).
"""
import argparse
import csv
import math
import struct
import sys

NEAR, FAR = 16.0, 20000.0
HFOV = math.radians(90.0)
W, H = 960.0, 544.0


def scene_header(path):
    d = open(path, "rb").read(96)
    if d[:4] != b"VSC1":
        raise SystemExit("%s: not a VSC1 scene" % path)
    ver, hdr = struct.unpack_from("<HH", d, 4)
    flags, vcount, icount, draws, mats, tex = struct.unpack_from("<6I", d, 8)
    bmin = struct.unpack_from("<3f", d, 32)
    bmax = struct.unpack_from("<3f", d, 44)
    off_vertices, off_indices, off_draws, off_materials, off_textures, off_strings = \
        struct.unpack_from("<6I", d, 56)
    string_bytes, lmc, off_lm = struct.unpack_from("<3I", d, 80)
    return dict(version=ver, flags=flags, vertices=vcount, indices=icount,
                triangles=icount // 3, draws=draws, materials=mats, textures=tex,
                bounds_min=bmin, bounds_max=bmax, lightmaps=lmc)


def basis(yaw, pitch):
    f = (math.cos(yaw) * math.cos(pitch), math.sin(yaw) * math.cos(pitch), math.sin(pitch))
    # right = normalize(cross(world_up, forward)); world up is +Z
    rx, ry, rz = -f[1], f[0], 0.0
    n = math.sqrt(rx * rx + ry * ry + rz * rz)
    if n < 1e-9:
        rx, ry, rz, n = 1.0, 0.0, 0.0, 1.0
    right = (rx / n, ry / n, rz / n)
    up = (right[1] * f[2] - right[2] * f[1],
          right[2] * f[0] - right[0] * f[2],
          right[0] * f[1] - right[1] * f[0])
    return f, right, up


def planes(yaw, pitch):
    t_h = math.tan(HFOV / 2.0)
    t_v = t_h / (W / H)
    f, r, u = basis(yaw, pitch)

    def plane(nx, ny, nz):
        # point p is inside when dot(n, p) >= 0, in camera-centred coordinates
        n = (nx, ny, nz)
        ln = math.sqrt(sum(x * x for x in n))
        return tuple(x / ln for x in n)

    return {
        "left": plane(f[0] * t_h + r[0], f[1] * t_h + r[1], f[2] * t_h + r[2]),
        "right": plane(f[0] * t_h - r[0], f[1] * t_h - r[1], f[2] * t_h - r[2]),
        "bottom": plane(f[0] * t_v + u[0], f[1] * t_v + u[1], f[2] * t_v + u[2]),
        "top": plane(f[0] * t_v - u[0], f[1] * t_v - u[1], f[2] * t_v - u[2]),
    }, NEAR, FAR


def visible(row, cam, pl, f):
    x0, y0, z0 = row["bmin"]
    x1, y1, z1 = row["bmax"]
    cx, cy, cz = cam
    corners = [(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)]
    ds = [(p[0] - cx) * f[0] + (p[1] - cy) * f[1] + (p[2] - cz) * f[2] for p in corners]
    if max(ds) < NEAR or min(ds) > FAR:
        return False
    for n in pl.values():
        if all(n[0] * (p[0] - cx) + n[1] * (p[1] - cy) + n[2] * (p[2] - cz) < 0.0
               for p in corners):
            return False
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("scene")
    ap.add_argument("census")
    ap.add_argument("--view", action="append", default=[],
                    help="X,Y,Z,YAW[,PITCH] (radians)")
    ap.add_argument("--label", action="append", default=[])
    a = ap.parse_args()
    hdr = scene_header(a.scene)
    rows = []
    for r in csv.DictReader(open(a.census)):
        if r["level"] == "level":
            continue
        bmin = (float(r["minx"]), float(r["miny"]), float(r["minz"]))
        bmax = (float(r["maxx"]), float(r["maxy"]), float(r["maxz"]))
        rows.append(dict(tris=int(r["tris"]), slot=int(r["slot"]),
                         level=r["level"], material=r["material"], texture=r["texture"],
                         cull=float(r["cull"]), bmin=bmin, bmax=bmax))
    total_tris = sum(r["tris"] for r in rows)
    slots = {r["slot"] for r in rows}
    print("scene %s: %d tris, %d draw slots (header: %d tris, %d draws), "
          "%d/%d/%d materials/textures/lightmaps, bounds (%.0f %.0f %.0f)-(%.0f %.0f %.0f)" %
          (a.scene, total_tris, len(slots), hdr["triangles"], hdr["draws"],
           hdr["materials"], hdr["textures"], hdr["lightmaps"], *hdr["bounds_min"],
           *hdr["bounds_max"]))
    print("views: %d" % len(a.view))
    views = a.view or ["0,0,0,0"]
    labels = a.label or [""] * len(views)
    for vi, text in enumerate(views):
        vals = [float(x) for x in text.split(",")]
        cam = tuple(vals[:3])
        yaw = vals[3] if len(vals) > 3 else 0.0
        pitch = vals[4] if len(vals) > 4 else 0.0
        pl, near, far = planes(yaw, pitch)
        f, _, _ = basis(yaw, pitch)
        vis = []
        for r in rows:
            if not visible(r, cam, pl, f):
                continue
            vis.append(r)
        tris = sum(r["tris"] for r in vis)
        dslots = {r["slot"] for r in vis}
        # cooked CullDistance: the engine drops the primitive when the view is
        # farther than CullDistance from its bounds origin (here the AABB centre).
        kept = []
        dist_culled = 0
        for r in vis:
            c = r["cull"]
            if c > 0.0:
                cx = (r["bmin"][0] + r["bmax"][0]) * 0.5
                cy = (r["bmin"][1] + r["bmax"][1]) * 0.5
                cz = (r["bmin"][2] + r["bmax"][2]) * 0.5
                d = math.sqrt((cx - cam[0]) ** 2 + (cy - cam[1]) ** 2 + (cz - cam[2]) ** 2)
                if d > c:
                    dist_culled += r["tris"]
                    continue
            kept.append(r)
        dtris = sum(r["tris"] for r in kept)
        dslots2 = {r["slot"] for r in kept}
        print("view %d %s (%.0f %.0f %.0f yaw %.1f pitch %.1f): "
              "all %d tris/%d draws | frustum %d tris/%d draws (%.0f%%) | "
              "+distance %d tris/%d draws (%d tris distance-culled)" %
              (vi, labels[vi] if vi < len(labels) else "", cam[0], cam[1], cam[2],
               math.degrees(yaw), math.degrees(pitch), total_tris, len(slots), tris,
               len(dslots), 100.0 * tris / max(total_tris, 1), dtris, len(dslots2),
               dist_culled))
        per_level = {}
        for r in vis:
            e = per_level.setdefault(r["level"], [0, set()])
            e[0] += r["tris"]
            e[1].add(r["slot"])
        for level in sorted(per_level, key=lambda k: -per_level[k][0]):
            t, sl = per_level[level]
            print("    %-30s %8d tris %4d draws" % (level, t, len(sl)))


if __name__ == "__main__":
    main()
