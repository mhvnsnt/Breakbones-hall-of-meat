using Arena.Collision.Cluster;
using Arena.Collision.Compression;
using Arena.Collision.Math;
using Arena.Collision.Rw;
using System.Buffers.Binary;
using System.Numerics;

namespace Arena.Collision.Serialization;

// One ClusteredMeshCluster blob. First 16 bytes = in-memory struct layout (clusteredmeshcluster.h):
// unitCount..totalSize, vertexCount, normalCount, compressionMode, padding[3].
// ClusteredMeshCluster::Serialize archives compressionMode before vertexCount in some versions; on-disk
// layout matches the struct fields (clusteredmeshcluster.h:425-433).
// Vertex payload, then unit stream at BytesPerTriangleUnit each.
public static class ClusterBinarySerializer
{
    private const int ClusterHeaderSize = 16;
    // UNITTYPE_TRIANGLE (1) | UNITFLAG_EDGEANGLE (0x20) | surface-id present (0x80).
    private const byte UnitFlags = 0xA1;
    // flag + 3 local vert idx + 3 edge-code bytes + 2-byte surface id LE. Matches Skate collision unit stream.
    public const int BytesPerTriangleUnit = 9;
    private const int UnitSize = BytesPerTriangleUnit;

    // surfaceIds: null = 0 for all tris; else one per validated triangle index (unitId).
    public static byte[] Serialize(
        RwUnitCluster cluster,
        float granularity,
        IReadOnlyList<(int V0, int V1, int V2)> validatedTris,
        bool forceUncompressed,
        IReadOnlyList<int>? surfaceIds = null)
    {
        // RW invariant: vertexIDs must be sorted+compressed before GetVertexCode, else the unit stream gets
        // invalid vertex indices ("stringy" meshes). Enforce here and rebuild Vertices/VertexMap to match dedup/sort.
        if (cluster.Vertices.Count != cluster.VertexIds.Count)
            throw new InvalidOperationException($"Cluster Vertices/VertexIds mismatch: verts={cluster.Vertices.Count} ids={cluster.VertexIds.Count}.");
        var posByGlobalId = new Dictionary<int, Vector3>(cluster.VertexIds.Count);
        for (int i = 0; i < cluster.VertexIds.Count; i++)
        {
            int gid = cluster.VertexIds[i];
            // unique in a well-formed cluster; on dupes last wins (positions should be identical).
            posByGlobalId[gid] = cluster.Vertices[i];
        }
        ClusterVertexSet.SortAndCompress(cluster);
        cluster.Vertices.Clear();
        foreach (int gid in cluster.VertexIds)
        {
            if (!posByGlobalId.TryGetValue(gid, out var p))
                throw new InvalidOperationException($"Cluster missing vertex position for global vertex id {gid}.");
            cluster.Vertices.Add(p);
        }
        cluster.VertexMap.Clear();
        for (int i = 0; i < cluster.VertexIds.Count; i++)
            cluster.VertexMap[cluster.VertexIds[i]] = i;

        int unitCount = cluster.UnitIds.Count;
        int unitDataSize = unitCount * UnitSize;
        if (unitCount > ushort.MaxValue)
            throw new InvalidOperationException($"Cluster unit count exceeds u16 header field: {unitCount}.");
        if (unitDataSize > ushort.MaxValue)
            throw new InvalidOperationException($"Cluster unit data size exceeds u16 header field: {unitDataSize}.");
        if ((uint)cluster.NumVertices > byte.MaxValue)
            throw new InvalidOperationException($"Cluster vertex count exceeds u8 header field: {cluster.NumVertices}.");

        byte compressionMode;
        (int X, int Y, int Z) offset;
        byte[] payload;

        if (forceUncompressed)
        {
            compressionMode = CompressionConstants.VerticesUncompressed;
            offset = (0, 0, 0);
            payload = SerializeClusterUncompressed.Serialize(cluster.Vertices);
        }
        else
        {
            (compressionMode, offset) = DetermineCompressionMode.Execute(cluster.Vertices, granularity);
            cluster.CompressionMode = compressionMode;
            cluster.ClusterOffset = offset;
            try
            {
                payload = compressionMode switch
                {
                    CompressionConstants.VerticesUncompressed => SerializeClusterUncompressed.Serialize(cluster.Vertices),
                    CompressionConstants.Vertices16BitCompressed => SerializeCluster16Bit.Serialize(cluster.Vertices, granularity, offset),
                    _ => SerializeCluster32Bit.Serialize(cluster.Vertices, granularity)
                };
            }
            catch (InvalidOperationException ex)
            {
                // overflow fallback: 16-bit -> 32-bit -> uncompressed; 32-bit -> uncompressed; else rethrow.
                string msg = ex.Message ?? string.Empty;
                if (msg.Contains("16-bit compression overflow", StringComparison.OrdinalIgnoreCase))
                {
                    compressionMode = CompressionConstants.Vertices32BitCompressed;
                    cluster.CompressionMode = compressionMode;
                    cluster.ClusterOffset = (0, 0, 0);
                    try
                    {
                        payload = SerializeCluster32Bit.Serialize(cluster.Vertices, granularity);
                    }
                    catch (InvalidOperationException ex2)
                    {
                        string msg2 = ex2.Message ?? string.Empty;
                        if (msg2.Contains("32-bit compression overflow", StringComparison.OrdinalIgnoreCase))
                        {
                            compressionMode = CompressionConstants.VerticesUncompressed;
                            cluster.CompressionMode = compressionMode;
                            cluster.ClusterOffset = (0, 0, 0);
                            payload = SerializeClusterUncompressed.Serialize(cluster.Vertices);
                        }
                        else
                        {
                            throw;
                        }
                    }
                }
                else if (msg.Contains("32-bit compression overflow", StringComparison.OrdinalIgnoreCase))
                {
                    compressionMode = CompressionConstants.VerticesUncompressed;
                    cluster.CompressionMode = compressionMode;
                    cluster.ClusterOffset = (0, 0, 0);
                    payload = SerializeClusterUncompressed.Serialize(cluster.Vertices);
                }
                else
                {
                    throw;
                }
            }
        }

        int vertexSectionEnd = ClusterHeaderSize + payload.Length;
        long vertexSectionEndAligned = AlignmentHelpers.AlignQw(vertexSectionEnd);

        ushort normalStartValue;
        ushort unitDataStartValue;
        if (compressionMode == CompressionConstants.VerticesUncompressed)
        {
            if (cluster.NumVertices > ushort.MaxValue)
                throw new InvalidOperationException($"Cluster vertex count exceeds u16 header field: {cluster.NumVertices}.");
            normalStartValue = (ushort)cluster.NumVertices;
            unitDataStartValue = (ushort)cluster.NumVertices;
        }
        else
        {
            long packedStart = (vertexSectionEndAligned - ClusterHeaderSize) / 16;
            if (packedStart > ushort.MaxValue)
                throw new InvalidOperationException($"Packed vertex section start exceeds u16 header field: {packedStart}.");
            normalStartValue = (ushort)packedStart;
            unitDataStartValue = normalStartValue;
        }

        if (vertexSectionEndAligned > int.MaxValue)
            throw new InvalidOperationException($"Cluster vertex section aligned offset too large: {vertexSectionEndAligned}.");
        var outList = new List<byte>(ClusterHeaderSize + (int)vertexSectionEndAligned + unitCount * UnitSize + 16);

        WriteBeU16(outList, (ushort)unitCount);
        WriteBeU16(outList, (ushort)unitDataSize);
        WriteBeU16(outList, unitDataStartValue);
        WriteBeU16(outList, normalStartValue);
        int totalSizePlaceholder = outList.Count;
        WriteBeU16(outList, 0);
        outList.Add((byte)cluster.NumVertices);
        outList.Add(0);
        outList.Add(compressionMode);
        outList.Add(0);
        outList.Add(0);
        outList.Add(0);

        outList.AddRange(payload);
        // vertexSectionEndAligned is absolute from cluster start (includes the 16-byte header).
        // Padding to (header + alignedOffset) over-pads by 16 bytes and corrupts unit stream offsets.
        while (outList.Count < vertexSectionEndAligned)
            outList.Add(0);

        for (int i = 0; i < cluster.UnitIds.Count; i++)
        {
            int unitId = cluster.UnitIds[i];
            var tri = validatedTris[unitId];
            if (!cluster.VertexMap.TryGetValue(tri.V0, out int v0Local) ||
                !cluster.VertexMap.TryGetValue(tri.V1, out int v1Local) ||
                !cluster.VertexMap.TryGetValue(tri.V2, out int v2Local))
            {
                throw new InvalidOperationException($"Cluster vertex not found for unitId={unitId}. tri=({tri.V0},{tri.V1},{tri.V2}) clusterVerts={cluster.VertexIds.Count}.");
            }
            // RenderWare local vertex indices are uint8 [0..254]. 0xFF reserved.
            if ((uint)v0Local >= cluster.VertexIds.Count || (uint)v1Local >= cluster.VertexIds.Count || (uint)v2Local >= cluster.VertexIds.Count)
                throw new InvalidOperationException($"Cluster produced invalid local vertex index for unitId={unitId}: ({v0Local},{v1Local},{v2Local}) numVerts={cluster.VertexIds.Count}.");
            if (v0Local > 254 || v1Local > 254 || v2Local > 254)
                throw new InvalidOperationException($"Cluster local vertex index exceeds 254 (0xFF reserved). unitId={unitId} v=({v0Local},{v1Local},{v2Local}) numVerts={cluster.VertexIds.Count}.");

            outList.Add(UnitFlags);
            outList.Add((byte)v0Local);
            outList.Add((byte)v1Local);
            outList.Add((byte)v2Local);
            if (!cluster.EdgeCodes.TryGetValue(unitId, out var ec))
            {
                throw new InvalidOperationException(
                    $"Missing edge codes for unitId={unitId} in cluster {cluster.ClusterId}. " +
                    "All units must have generated edge codes.");
            }
            ValidateEdgeCodeByte(ec.Item1, unitId, cluster.ClusterId, 0);
            ValidateEdgeCodeByte(ec.Item2, unitId, cluster.ClusterId, 1);
            ValidateEdgeCodeByte(ec.Item3, unitId, cluster.ClusterId, 2);
            outList.Add((byte)ec.Item1);
            outList.Add((byte)ec.Item2);
            outList.Add((byte)ec.Item3);
            int surfaceId = (surfaceIds != null && unitId < surfaceIds.Count) ? surfaceIds[unitId] : 0;
            WriteLeU16(outList, (ushort)(surfaceId & 0xFFFF));
        }

        int actualUnitBytes = outList.Count - (int)vertexSectionEndAligned;
        int pad = (int)AlignmentHelpers.AlignQw(actualUnitBytes) - actualUnitBytes;
        for (int i = 0; i < pad; i++) outList.Add(0);

        // ClusteredMeshCluster::totalSize = full cluster size in bytes from cluster base (includes 16-byte header).
        int finalTotalSizeBytes = outList.Count;
        if (finalTotalSizeBytes > ushort.MaxValue)
        {
            throw new InvalidOperationException(
                $"Cluster total size exceeds u16 header field: {finalTotalSizeBytes} > {ushort.MaxValue}.");
        }
        ushort totalSizeValue = (ushort)finalTotalSizeBytes;
        var outArr = outList.ToArray();
        BinaryPrimitives.WriteUInt16BigEndian(outArr.AsSpan(totalSizePlaceholder, 2), totalSizeValue);
        return outArr;
    }

    private static void WriteBeU16(List<byte> list, ushort v)
    {
        var s = new byte[2];
        BinaryPrimitives.WriteUInt16BigEndian(s, v);
        list.AddRange(s);
    }

    private static void WriteLeU16(List<byte> list, ushort v)
    {
        var s = new byte[2];
        BinaryPrimitives.WriteUInt16LittleEndian(s, v);
        list.AddRange(s);
    }

    // Each encoded edge cosine is a full uint8_t (angle nibble + EDGEFLAG_*). clusteredmeshcluster.h.
    private static void ValidateEdgeCodeByte(int value, int unitId, uint clusterId, int edgeIndex)
    {
        if ((uint)value > byte.MaxValue)
        {
            throw new InvalidOperationException(
                $"Edge code out of byte range for unitId={unitId}, cluster={clusterId}, edge={edgeIndex}: {value}.");
        }
    }
}
