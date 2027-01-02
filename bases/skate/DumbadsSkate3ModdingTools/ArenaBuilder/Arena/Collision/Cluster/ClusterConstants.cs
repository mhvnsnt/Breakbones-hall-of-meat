namespace Arena.Collision.Cluster;

// RenderWare: clusteredmeshcluster.h line 245. Skate 3: triangles only (no quads).
public static class ClusterConstants
{
    public const int MaxVertexCount = 255;

    // Max vertices per unit. RenderWare uses 4 for worst-case quads; Skate 3 is triangles-only so use 3.
    public const int MaxVerticesPerUnit = 3;
}
