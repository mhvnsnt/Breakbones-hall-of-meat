using System.Numerics;

namespace Arena.Collision.Rw;

// Working set for one mesh cluster during build. rw::collision::meshbuilder::detail::UnitCluster
// in meshbuilder/detail/unitcluster.h: clusterID, clusterOffset (16-bit mode), unitIDs/numUnits,
// vertexIDs/numVertices, compressionMode (C++ pads m_padding[3] after compressionMode; not modeled here).
// Sort/compress and GetVertexCode live in ClusterVertexSet / ClusterUnitOps.
public sealed class RwUnitCluster
{
    // clusterID (uint32_t).
    public uint ClusterId { get; set; }

    // 16-bit compression origin. ClusteredMeshCluster::Vertex32 clusterOffset.
    public RwVertex32 ClusterOffset { get; set; }

    // Triangle indices in this cluster. unitIDs / UnitID.
    public List<int> UnitIds { get; } = new();

    public uint NumUnits => (uint)UnitIds.Count;

    // Global mesh vertex indices. vertexIDs / VertexSet.
    public List<int> VertexIds { get; } = new();

    public uint NumVertices => (uint)VertexIds.Count;

    // uint8_t compressionMode (uncompressed / 16-bit / 32-bit).
    public byte CompressionMode { get; set; }

    // Decoded vertex positions after compression. Not in the C++ UnitCluster struct.
    public List<Vector3> Vertices { get; } = new();

    // Global vertex id to local code. Pipeline helper, not in C++ UnitCluster.
    public Dictionary<int, int> VertexMap { get; } = new();

    // Byte offset in serialized cluster stream. Pipeline helper.
    public long ByteOffsetStart { get; set; }

    // Per-triangle edge codes. Pipeline extension for Skate cluster encoding.
    public Dictionary<int, (int E0, int E1, int E2)> EdgeCodes { get; } = new();
}
