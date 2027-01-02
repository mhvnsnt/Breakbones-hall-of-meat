using Arena.Collision.KdTree;
using Arena.Collision.Rw;
using System.Numerics;

namespace Arena.Collision.ClusteredMesh;

//
// Result of ClusteredMeshPipeline.BuildComplete: clusters, runtime KD-tree, world AABB from the KD build
// root, validated triangle lists (with original indices). Binary serialization is separate
// (ClusteredMeshBinarySerializer).
//
public sealed class ClusteredMeshPipelineResult
{
    public IReadOnlyList<RwUnitCluster> Clusters { get; init; } = null!;
    public IReadOnlyList<KdTreeNode> KdTreeNodes { get; init; } = null!;
    public Vector3 BboxMin { get; init; }
    public Vector3 BboxMax { get; init; }
    // Validated triangle list (degenerate triangles removed).
    public IReadOnlyList<(int V0, int V1, int V2)> ValidatedTriangles { get; init; } = null!;
    //
    // For each entry in ValidatedTriangles, stores the original triangle index from the input list.
    // Required to keep per-face metadata (e.g. surface IDs) aligned after degenerate filtering.
    //
    public IReadOnlyList<int> ValidatedTriangleOriginalIndices { get; init; } = null!;
}
