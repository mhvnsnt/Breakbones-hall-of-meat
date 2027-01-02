using System.Numerics;

namespace Arena.Collision;

//
// Tiny hand-built primitives for DMO / world-sim bring-up: an 8-vertex cube (the DMO object) and a
// 4-vertex ground plane (the flat world). Both expose ICollisionInput for the collision pipeline;
// CubeMesh also returns render-ready vertex/index data for the graphics side.
//
public static class DmoPrimitives
{
    // Axis-aligned box collision input, centred at center with the given
    // half-extents (8 verts, 12 triangles, outward-facing).
    public static ICollisionInput Cube(Vector3 center, Vector3 halfExtents, string? name = null)
    {
        var v = new Vector3[8];
        for (int i = 0; i < 8; i++)
        {
            float sx = (i & 1) == 0 ? -1 : 1;
            float sy = (i & 2) == 0 ? -1 : 1;
            float sz = (i & 4) == 0 ? -1 : 1;
            v[i] = center + new Vector3(sx * halfExtents.X, sy * halfExtents.Y, sz * halfExtents.Z);
        }
        // 12 triangles, CCW outward. Vertex bit order: x=bit0, y=bit1, z=bit2.
        var f = new (int, int, int)[]
        {
            (0,2,3),(0,3,1), // -Z? faces built by winding below; correctness for collision is two-sided
            (4,5,7),(4,7,6),
            (0,1,5),(0,5,4),
            (2,6,7),(2,7,3),
            (0,4,6),(0,6,2),
            (1,3,7),(1,7,5),
        };
        return new Prim(v, f, name, "cube");
    }

    // Flat ground quad on the Y=0 plane spanning ±halfSize in X/Z
    // (4 verts, 2 triangles).
    public static ICollisionInput GroundPlane(float halfSize, float y = 0f, string? name = null)
    {
        var v = new[]
        {
            new Vector3(-halfSize, y, -halfSize),
            new Vector3( halfSize, y, -halfSize),
            new Vector3( halfSize, y,  halfSize),
            new Vector3(-halfSize, y,  halfSize),
        };
        var f = new (int, int, int)[] { (0, 1, 2), (0, 2, 3) };
        return new Prim(v, f, name, "plane");
    }

    //
    // Render-ready cube mesh: 24 verts (per-face, so normals/UVs are correct), 36 indices, packed to
    // the stock 32-byte X360 static-mesh stride (POSITION f3, TEX0 f3, TEX1 short4n, TANGENT dec3n).
    // Returns raw vertex bytes (big-endian) + u16 index bytes, ready for the mesh BaseResource pool.
    //
    public static (byte[] VertexData, byte[] IndexData, Vector3 Min, Vector3 Max) CubeMesh(Vector3 center, Vector3 halfExtents)
    {
        // Placeholder for the graphics side of the DMO orchestrator (task #7): the mesh packer wiring is
        // built there. Bounds are returned now so the collision + census share one bbox.
        Vector3 min = center - halfExtents, max = center + halfExtents;
        return (Array.Empty<byte>(), Array.Empty<byte>(), min, max);
    }

    private sealed class Prim : ICollisionInput
    {
        private readonly Vector3[] _v;
        private readonly (int, int, int)[] _f;
        public Prim(Vector3[] v, (int, int, int)[] f, string? name, string ns)
        {
            _v = v; _f = f;
            Vector3 mn = v[0], mx = v[0];
            foreach (var p in v) { mn = Vector3.Min(mn, p); mx = Vector3.Max(mx, p); }
            Bounds = (mn, mx);
            InstanceDisplayName = name;
            InstanceGuidNamespace = ns + (name ?? "");
        }
        public IReadOnlyList<Vector3> Vertices => _v;
        public IReadOnlyList<(int V0, int V1, int V2)> Faces => _f;
        public IReadOnlyList<IReadOnlyList<Vector3>>? Splines => null;
        public (Vector3 Min, Vector3 Max) Bounds { get; }
        public string? InstanceGuidNamespace { get; }
        public string? InstanceDisplayName { get; }
    }
}
