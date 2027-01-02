using System.Numerics;

namespace Arena.Collision;

//
// Approximates a triangle mesh as axis-aligned boxes (voxelize solid, greedy-merge filled cells), so a DMO
// collides as multiple box primitives (rw::physics MappedArray-B) instead of one loose AABB. Better
// resting/tipping, still the box-vs-plane/triangle contact the engine runs.
//
public static class BoxDecomposer
{
    public readonly record struct Box(Vector3 Center, Vector3 Half);

    // Overload for triangle-tuple faces (ICollisionInput.Faces).
    public static List<Box> Decompose(IReadOnlyList<Vector3> verts, IReadOnlyList<(int A, int B, int C)> tris, int resolution = 12)
    {
        var flat = new List<int>(tris.Count * 3);
        foreach (var (a, b, c) in tris) { flat.Add(a); flat.Add(b); flat.Add(c); }
        return Decompose(verts, flat, resolution);
    }

    // resolution: Grid cells along the longest axis (higher = more boxes = more accurate).
    public static List<Box> Decompose(IReadOnlyList<Vector3> verts, IReadOnlyList<int> faces, int resolution = 12)
    {
        var result = new List<Box>();
        if (verts.Count == 0 || faces.Count < 3) return result;

        Vector3 min = new(float.MaxValue), max = new(float.MinValue);
        foreach (var v in verts) { min = Vector3.Min(min, v); max = Vector3.Max(max, v); }
        Vector3 ext = max - min;
        float cell = System.MathF.Max(System.MathF.Max(ext.X, System.MathF.Max(ext.Y, ext.Z)) / System.Math.Max(2, resolution), 1e-4f);
        int nx = System.Math.Max(1, (int)System.MathF.Ceiling(ext.X / cell));
        int ny = System.Math.Max(1, (int)System.MathF.Ceiling(ext.Y / cell));
        int nz = System.Math.Max(1, (int)System.MathF.Ceiling(ext.Z / cell));
        var half = new Vector3(cell * 0.5f);

        // 0 = empty, 1 = surface, 2 = outside, 3 = solid (surface or interior).
        var g = new byte[nx * ny * nz];
        int Idx(int x, int y, int z) => (z * ny + y) * nx + x;
        Vector3 CellCenter(int x, int y, int z) => min + new Vector3((x + 0.5f) * cell, (y + 0.5f) * cell, (z + 0.5f) * cell);

        // 1) Surface voxelize (triangle vs cell-AABB, SAT).
        for (int t = 0; t + 2 < faces.Count; t += 3)
        {
            Vector3 a = verts[faces[t]], b = verts[faces[t + 1]], c = verts[faces[t + 2]];
            Vector3 tmin = Vector3.Min(a, Vector3.Min(b, c)), tmax = Vector3.Max(a, Vector3.Max(b, c));
            int x0 = Clamp((int)System.MathF.Floor((tmin.X - min.X) / cell), nx), x1 = Clamp((int)System.MathF.Floor((tmax.X - min.X) / cell), nx);
            int y0 = Clamp((int)System.MathF.Floor((tmin.Y - min.Y) / cell), ny), y1 = Clamp((int)System.MathF.Floor((tmax.Y - min.Y) / cell), ny);
            int z0 = Clamp((int)System.MathF.Floor((tmin.Z - min.Z) / cell), nz), z1 = Clamp((int)System.MathF.Floor((tmax.Z - min.Z) / cell), nz);
            for (int z = z0; z <= z1; z++)
                for (int y = y0; y <= y1; y++)
                    for (int x = x0; x <= x1; x++)
                        if (g[Idx(x, y, z)] == 0 && TriBoxOverlap(CellCenter(x, y, z), half, a, b, c))
                            g[Idx(x, y, z)] = 1;
        }

        // 2) Flood-fill "outside" from the grid boundary through empty cells. watertight meshes get a solid
        // interior; open meshes just get the surface shell.
        var stack = new Stack<int>();
        void Seed(int x, int y, int z) { int i = Idx(x, y, z); if (g[i] == 0) { g[i] = 2; stack.Push(i); } }
        for (int y = 0; y < ny; y++) for (int x = 0; x < nx; x++) { Seed(x, y, 0); Seed(x, y, nz - 1); }
        for (int z = 0; z < nz; z++) for (int x = 0; x < nx; x++) { Seed(x, 0, z); Seed(x, ny - 1, z); }
        for (int z = 0; z < nz; z++) for (int y = 0; y < ny; y++) { Seed(0, y, z); Seed(nx - 1, y, z); }
        while (stack.Count > 0)
        {
            int i = stack.Pop();
            int x = i % nx, y = (i / nx) % ny, z = i / (nx * ny);
            if (x > 0) Seed(x - 1, y, z); if (x < nx - 1) Seed(x + 1, y, z);
            if (y > 0) Seed(x, y - 1, z); if (y < ny - 1) Seed(x, y + 1, z);
            if (z > 0) Seed(x, y, z - 1); if (z < nz - 1) Seed(x, y, z + 1);
        }

        // solid = surface OR (empty AND not reached from outside).
        for (int i = 0; i < g.Length; i++) g[i] = (byte)(g[i] == 2 ? 0 : (g[i] == 0 || g[i] == 1 ? 3 : 0));

        // Bucket vertices by cell so each merged box can be tightened to the mesh geometry it contains.
        // grid cells over-extend the box; shrinking to the contained vertices' AABB wraps the shape tightly.
        var cellVerts = new List<int>[g.Length];
        for (int vi = 0; vi < verts.Count; vi++)
        {
            var v = verts[vi];
            int cx = Clamp((int)((v.X - min.X) / cell), nx), cy = Clamp((int)((v.Y - min.Y) / cell), ny), cz = Clamp((int)((v.Z - min.Z) / cell), nz);
            (cellVerts[Idx(cx, cy, cz)] ??= new List<int>()).Add(vi);
        }

        // 3) Greedy-merge solid cells into maximal boxes, then tighten each to contained vertices.
        var claimed = new bool[g.Length];
        for (int z = 0; z < nz; z++)
            for (int y = 0; y < ny; y++)
                for (int x = 0; x < nx; x++)
                {
                    int i0 = Idx(x, y, z);
                    if (g[i0] != 3 || claimed[i0]) continue;
                    int xl = 1; while (x + xl < nx && Free(x + xl, y, z)) xl++;
                    int yl = 1; while (y + yl < ny && RowFree(x, xl, y + yl, z)) yl++;
                    int zl = 1; while (z + zl < nz && SlabFree(x, xl, y, yl, z + zl)) zl++;

                    Vector3 tmin = new(float.MaxValue), tmax = new(float.MinValue);
                    bool hasVerts = false;
                    for (int zz = z; zz < z + zl; zz++)
                        for (int yy = y; yy < y + yl; yy++)
                            for (int xx = x; xx < x + xl; xx++)
                            {
                                claimed[Idx(xx, yy, zz)] = true;
                                var lst = cellVerts[Idx(xx, yy, zz)];
                                if (lst != null) foreach (int vi in lst) { var v = verts[vi]; tmin = Vector3.Min(tmin, v); tmax = Vector3.Max(tmax, v); hasVerts = true; }
                            }

                    Vector3 gmin = min + new Vector3(x * cell, y * cell, z * cell);
                    Vector3 gmax = min + new Vector3((x + xl) * cell, (y + yl) * cell, (z + zl) * cell);
                    // Tighten to contained geometry (clamped inside the grid box); interior boxes keep grid bounds.
                    Vector3 bmin = hasVerts ? Vector3.Clamp(tmin, gmin, gmax) : gmin;
                    Vector3 bmax = hasVerts ? Vector3.Clamp(tmax, gmin, gmax) : gmax;
                    // A flat plate of vertices (all on one X/Y/Z level, e.g. a seesaw plank surface or fulcrum
                    // base) tightens to ~zero thickness on that axis. zero-thickness box makes no reliable
                    // contact, so the object rests on a higher box and the flat part phases through the floor.
                    // Where the tightened extent is near-degenerate, fall back to the grid-cell extent on that
                    // axis so the box keeps real thickness and reaches the mesh surface.
                    float degen = cell * 0.25f;
                    if (bmax.X - bmin.X < degen) { bmin.X = gmin.X; bmax.X = gmax.X; }
                    if (bmax.Y - bmin.Y < degen) { bmin.Y = gmin.Y; bmax.Y = gmax.Y; }
                    if (bmax.Z - bmin.Z < degen) { bmin.Z = gmin.Z; bmax.Z = gmax.Z; }
                    Vector3 bhalf = Vector3.Max((bmax - bmin) * 0.5f, new Vector3(1e-3f));
                    result.Add(new Box((bmin + bmax) * 0.5f, bhalf));

                    bool Free(int cx, int cy, int cz) { int i = Idx(cx, cy, cz); return g[i] == 3 && !claimed[i]; }
                    bool RowFree(int rx, int rxl, int ry, int rz) { for (int k = 0; k < rxl; k++) if (!Free(rx + k, ry, rz)) return false; return true; }
                    bool SlabFree(int sx, int sxl, int sy, int syl, int sz) { for (int j = 0; j < syl; j++) if (!RowFree(sx, sxl, sy + j, sz)) return false; return true; }
                }

        // Fallback: nothing solid (degenerate / thin mesh), one AABB box.
        if (result.Count == 0) result.Add(new Box((min + max) * 0.5f, Vector3.Max((max - min) * 0.5f, new Vector3(1e-3f))));
        return result;
    }

    private static int Clamp(int v, int n) => v < 0 ? 0 : (v >= n ? n - 1 : v);

    // Akenine-Möller triangle-vs-AABB overlap (SAT), box at center with half-extents.
    private static bool TriBoxOverlap(Vector3 c, Vector3 h, Vector3 a, Vector3 b, Vector3 cc)
    {
        Vector3 v0 = a - c, v1 = b - c, v2 = cc - c;
        Vector3 e0 = v1 - v0, e1 = v2 - v1, e2 = v0 - v2;

        if (!AxisTest(e0.Z, e0.Y, v0.Y, v0.Z, v2.Y, v2.Z, h.Y, h.Z)) return false;
        if (!AxisTest(-e0.Z, -e0.X, v0.X, v0.Z, v2.X, v2.Z, h.X, h.Z, true)) return false;
        if (!AxisTest(e0.Y, e0.X, v1.X, v1.Y, v2.X, v2.Y, h.X, h.Y, false, true)) return false;

        if (!AxisTest(e1.Z, e1.Y, v0.Y, v0.Z, v2.Y, v2.Z, h.Y, h.Z)) return false;
        if (!AxisTest(-e1.Z, -e1.X, v0.X, v0.Z, v2.X, v2.Z, h.X, h.Z, true)) return false;
        if (!AxisTest(e1.Y, e1.X, v0.X, v0.Y, v1.X, v1.Y, h.X, h.Y, false, true)) return false;

        if (!AxisTest(e2.Z, e2.Y, v0.Y, v0.Z, v1.Y, v1.Z, h.Y, h.Z)) return false;
        if (!AxisTest(-e2.Z, -e2.X, v0.X, v0.Z, v1.X, v1.Z, h.X, h.Z, true)) return false;
        if (!AxisTest(e2.Y, e2.X, v1.X, v1.Y, v2.X, v2.Y, h.X, h.Y, false, true)) return false;

        Vector3 mn = Vector3.Min(v0, Vector3.Min(v1, v2)), mx = Vector3.Max(v0, Vector3.Max(v1, v2));
        if (mn.X > h.X || mx.X < -h.X || mn.Y > h.Y || mx.Y < -h.Y || mn.Z > h.Z || mx.Z < -h.Z) return false;

        Vector3 nrm = Vector3.Cross(e0, e1);
        return PlaneBoxOverlap(nrm, v0, h);
    }

    // Generic edge-cross axis test (three permutations selected by flags to mirror the classic macros).
    private static bool AxisTest(float a, float b, float p0u, float p0v, float p1u, float p1v, float hu, float hv, bool sub = false, bool third = false)
    {
        float p0 = a * p0u - b * p0v;
        float p1 = a * p1u - b * p1v;
        float mn = System.MathF.Min(p0, p1), mx = System.MathF.Max(p0, p1);
        float rad = System.MathF.Abs(a) * hu + System.MathF.Abs(b) * hv;
        return !(mn > rad || mx < -rad);
    }

    private static bool PlaneBoxOverlap(Vector3 n, Vector3 vert, Vector3 h)
    {
        Vector3 vmin, vmax;
        vmin.X = n.X > 0 ? -h.X - vert.X : h.X - vert.X; vmax.X = n.X > 0 ? h.X - vert.X : -h.X - vert.X;
        vmin.Y = n.Y > 0 ? -h.Y - vert.Y : h.Y - vert.Y; vmax.Y = n.Y > 0 ? h.Y - vert.Y : -h.Y - vert.Y;
        vmin.Z = n.Z > 0 ? -h.Z - vert.Z : h.Z - vert.Z; vmax.Z = n.Z > 0 ? h.Z - vert.Z : -h.Z - vert.Z;
        if (Vector3.Dot(n, vmin) > 0) return false;
        return Vector3.Dot(n, vmax) >= 0;
    }
}
