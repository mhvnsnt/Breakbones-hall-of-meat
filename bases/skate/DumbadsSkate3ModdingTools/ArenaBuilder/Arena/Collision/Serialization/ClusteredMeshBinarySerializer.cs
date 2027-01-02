using Arena.Collision.ClusteredMesh;
using Arena.Collision.Math;
using System.Buffers.Binary;

namespace Arena.Collision.Serialization;

// ClusteredMesh -> binary. 96-byte header, KD-tree, cluster pointer array, cluster blobs.
public static class ClusteredMeshBinarySerializer
{
    private const int HeaderSize = 0x60;

    // mNumClusterTagBits from ClusteredMesh::UpdateNumTagBits (detail/fpu/clusteredmesh.h:393-396):
    // 1u + (uint32_t)(Log(mNumClusters)/Log(2)). max(1, numClusters) so count 0 doesn't hit undefined log.
    public static int ComputeMNumClusterTagBits(int numClusters) =>
        1 + (int)System.Math.Log2(System.Math.Max(1, numClusters));

    // Unit tag width from max cluster.unitDataSize (bytes): 1 + floor(log2(max(1, maxUnitDataSizeBytes))).
    public static int ComputeNumUnitTagBits(int maxUnitDataSizeBytes) =>
        1 + (int)System.Math.Log2(System.Math.Max(1, maxUnitDataSizeBytes));

    // EA m_numTagBits = mNumClusterTagBits + numUnitTagBits + 1 (extra bit for unit tri index in tag).
    // Not written as the aggregate tag in Skate builds.
    public static uint ComputeMNumTagBitsRenderWareAggregate(int numClusters, int maxUnitDataSizeBytes) =>
        (uint)(ComputeMNumClusterTagBits(numClusters) + ComputeNumUnitTagBits(maxUnitDataSizeBytes) + 1);

    // clusteredmeshcluster.h CMFlags. KD packed leaf index uses clusterId << 16 or << 20 (ClusteredMeshPipeline / AdjustKDTreeNodeEntriesForCluster).
    private const ushort CMFLAG_20BITCLUSTERINDEX = 4;
    private const ushort CMFLAG_ONESIDED = 16;

    // Query-side cluster/unit entry split width. RW callers use either
    // (mClusterParams.mFlags & CMFLAG_20BITCLUSTERINDEX) or (mMaxClusters <= 0x10000 ? 16 : 20). Keep both aligned.
    public static int ComputeUnitClusterIdShiftFromMaxClusters(int maxClusters) =>
        maxClusters <= 0x10000 ? 16 : 20;

    // Query-side loop: for (v = 0; mMaxClusters; ++v) mMaxClusters >>= 1;
    public static int ComputeV21FromMaxClusters(int maxClusters)
    {
        int v = 0;
        uint c = (uint)System.Math.Max(0, maxClusters);
        while (c != 0)
        {
            v++;
            c >>= 1;
        }
        return v;
    }

    // ClusterParams.mFlags for the serialized mesh.
    public static ushort ComputeClusterParamsFlags(int maxClusters)
    {
        ushort f = CMFLAG_ONESIDED;
        if (ComputeUnitClusterIdShiftFromMaxClusters(maxClusters) == 20)
            f |= CMFLAG_20BITCLUSTERINDEX;
        return f;
    }

    private static void ValidateQueryTagPacking(int maxClusters, uint mNumTagBits, int maxUnitDataSizeBytes)
    {
        // Query-side cluster-width term (v21/v29 style) from mMaxClusters bit width.
        int v21 = ComputeV21FromMaxClusters(maxClusters);
        int derivedUnitTagBits = (int)mNumTagBits - v21;
        if (derivedUnitTagBits < 0)
        {
            throw new InvalidOperationException(
                $"Invalid tag layout: m_numTagBits={mNumTagBits} < v21(maxClustersBitWidth)={v21}.");
        }

        // Query code packs unit offset as (offset >> 2); ensure this fits in derived unit-tag bits.
        int maxPackedUnitOffset = maxUnitDataSizeBytes > 0 ? ((maxUnitDataSizeBytes - 1) >> 2) : 0;
        int requiredPackedOffsetBits = maxPackedUnitOffset > 0
            ? 1 + (int)System.Math.Log2(maxPackedUnitOffset)
            : 0;
        if (requiredPackedOffsetBits > derivedUnitTagBits)
        {
            throw new InvalidOperationException(
                $"Query tag packing mismatch: packedOffsetBits={requiredPackedOffsetBits} exceeds derivedUnitTagBits={derivedUnitTagBits} (m_numTagBits={mNumTagBits}, v21={v21}, maxUnitDataSize={maxUnitDataSizeBytes}).");
        }
    }

    // surfaceIds: null = 0 for all; else one per validated triangle index.
    public static byte[] Serialize(
        ClusteredMeshPipelineResult result,
        float granularity,
        bool forceUncompressed,
        IReadOnlyList<int>? surfaceIds = null)
    {
        var clusters = result.Clusters;
        var kdTreeNodes = result.KdTreeNodes;
        var bboxMin = result.BboxMin;
        var bboxMax = result.BboxMax;
        var validatedTris = result.ValidatedTriangles;
        var validatedOrigIndices = result.ValidatedTriangleOriginalIndices;

        if (validatedOrigIndices == null || validatedOrigIndices.Count != validatedTris.Count)
            throw new InvalidOperationException(
                $"ValidatedTriangleOriginalIndices mismatch: tris={validatedTris.Count}, indices={(validatedOrigIndices == null ? -1 : validatedOrigIndices.Count)}.");

        IReadOnlyList<int>? validatedSurfaceIds = null;
        if (surfaceIds != null)
        {
            var remapped = new int[validatedTris.Count];
            for (int i = 0; i < validatedTris.Count; i++)
            {
                int orig = validatedOrigIndices[i];
                remapped[i] = (orig >= 0 && orig < surfaceIds.Count) ? surfaceIds[orig] : 0;
            }
            validatedSurfaceIds = remapped;
        }

        int numClusters = clusters.Count;
        int totalTriangles = 0;
        foreach (var c in clusters) totalTriangles += c.UnitIds.Count;

        int maxUnitDataSize = 0;
        foreach (var c in clusters)
        {
            int len = c.UnitIds.Count * ClusterBinarySerializer.BytesPerTriangleUnit;
            if (len > maxUnitDataSize) maxUnitDataSize = len;
        }

        uint mNumClusterTagBits = (uint)ComputeMNumClusterTagBits(numClusters);
        // EA ClusteredMesh::UpdateNumTagBits (clusteredmesh.h): m_numTagBits = clusterTagBits + unitTagBits + 1.
        // Older Skate tooling used (cluster + unit - 4); stock meshes follow the RW aggregate.
        uint mNumTagBits = ComputeMNumTagBitsRenderWareAggregate(numClusters, maxUnitDataSize);
        ValidateQueryTagPacking(numClusters, mNumTagBits, maxUnitDataSize);

        // 0x60 (96-byte) header reserved; KD-tree starts after it (offsets are wrong if not reserved).
        var header = new byte[HeaderSize];
        var hs = header.AsSpan();
        // procedural base (48 bytes: +0x00-0x2F)
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x00, 4), BitConverter.SingleToInt32Bits(bboxMin.X));
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x04, 4), BitConverter.SingleToInt32Bits(bboxMin.Y));
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x08, 4), BitConverter.SingleToInt32Bits(bboxMin.Z));
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x0C, 4), 0);
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x10, 4), BitConverter.SingleToInt32Bits(bboxMax.X));
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x14, 4), BitConverter.SingleToInt32Bits(bboxMax.Y));
        BinaryPrimitives.WriteInt32BigEndian(hs.Slice(0x18, 4), BitConverter.SingleToInt32Bits(bboxMax.Z));
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x1C, 4), 0);
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x20, 4), 0);              // m_vTable
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x24, 4), mNumTagBits);     // m_numTagBits
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x28, 4), (uint)totalTriangles);
        BinaryPrimitives.WriteUInt32BigEndian(hs.Slice(0x2C, 4), 0);              // m_flags

        var outList = new List<byte>(HeaderSize + 1024);
        outList.AddRange(header);

        int kdOff = (int)AlignmentHelpers.AlignQw(outList.Count);
        if (kdOff != HeaderSize)
            throw new InvalidOperationException($"ClusteredMesh KD-tree offset mismatch: expected 0x{HeaderSize:X}, got 0x{kdOff:X}.");
        while (outList.Count < kdOff) outList.Add(0);
        var kdBlob = KdTreeBinarySerializer.Serialize(kdTreeNodes, bboxMin, bboxMax, totalTriangles, kdOff);
        outList.AddRange(kdBlob);

        int clPtrOff = (int)AlignmentHelpers.AlignQw(outList.Count);
        while (outList.Count < clPtrOff) outList.Add(0);
        for (int i = 0; i < numClusters; i++)
        {
            WriteBeU32(outList, 0);
        }

        int blobsStart = (int)AlignmentHelpers.AlignQw(outList.Count);
        while (outList.Count < blobsStart) outList.Add(0);

        var clusterPtrs = new List<int>();
        for (int i = 0; i < clusters.Count; i++)
        {
            int cOff = outList.Count;
            clusterPtrs.Add(cOff);
            var clusterBlob = ClusterBinarySerializer.Serialize(clusters[i], granularity, validatedTris, forceUncompressed, validatedSurfaceIds);
            outList.AddRange(clusterBlob);
        }

        // Cluster pointers = absolute offset from ClusteredMesh base (ptr).
        // Fixup adds ptr to value at 0x34 so table addr = ptr+clPtrOff. Absolute values work in-game.
        byte[] outArr = outList.ToArray();
        for (int i = 0; i < clusterPtrs.Count; i++)
        {
            int clusterDataOffset = clusterPtrs[i];
            BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(clPtrOff + i * 4, 4), (uint)clusterDataOffset);
        }

        // ClusteredMesh fields (48 bytes: +0x30-0x5F)
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x30, 4), (uint)kdOff);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x34, 4), (uint)clPtrOff);

        uint granularityBits = BitConverter.SingleToUInt32Bits(granularity);
        int unitClusterIdShift = ComputeUnitClusterIdShiftFromMaxClusters(numClusters);
        ushort clusterParamsFlags = ComputeClusterParamsFlags(numClusters);
        bool flagIndicates20Bit = (clusterParamsFlags & CMFLAG_20BITCLUSTERINDEX) != 0;
        if (flagIndicates20Bit != (unitClusterIdShift == 20))
            throw new InvalidOperationException("ClusteredMesh shift/flag mismatch for KD entry decoding.");
        const byte clusterGroupIdSize = 0;
        const byte clusterSurfaceIdSize = 2; // unit stream uses 2-byte surface ids (ClusterBinarySerializer)
        ulong clusterParamsU64 = ((ulong)granularityBits << 32)
            | ((ulong)clusterParamsFlags << 16)
            | ((ulong)clusterGroupIdSize << 8)
            | clusterSurfaceIdSize;
        BinaryPrimitives.WriteUInt64BigEndian(outArr.AsSpan(0x38, 8), clusterParamsU64);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x40, 4), (uint)numClusters);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x44, 4), (uint)numClusters);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x48, 4), (uint)totalTriangles);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x4C, 4), (uint)totalTriangles);
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x50, 4), (uint)outArr.Length);
        BinaryPrimitives.WriteUInt16BigEndian(outArr.AsSpan(0x54, 2), 0);
        BinaryPrimitives.WriteUInt16BigEndian(outArr.AsSpan(0x56, 2), 0);
        outArr[0x58] = 128;
        outArr[0x59] = 0;
        outArr[0x5A] = 0;
        outArr[0x5B] = 0;
        BinaryPrimitives.WriteUInt32BigEndian(outArr.AsSpan(0x5C, 4), mNumClusterTagBits);

        return outArr;
    }

    private static void WriteBeU32(List<byte> list, uint v)
    {
        var s = new byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(s, v);
        list.AddRange(s);
    }
}
