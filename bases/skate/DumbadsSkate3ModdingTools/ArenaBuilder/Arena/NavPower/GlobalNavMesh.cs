using DotRecast.Recast;

namespace Arena.NavMesh;

//
// Handle wrapping a DotRecast RcPolyMesh built from the whole world's collision geometry.
// Passed to NavPowerPsgWriter.WriteTilePsgFromGlobalMesh for per-tile clipping + serialization.
//
public sealed class GlobalNavMesh
{
    internal RcPolyMesh Mesh { get; }

    // Number of convex polygons in the global nav mesh.
    public int PolygonCount => Mesh.npolys;

    internal GlobalNavMesh(RcPolyMesh mesh) => Mesh = mesh;
}
