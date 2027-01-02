using System.Buffers.Binary;
using System.Numerics;

namespace Arena.Collision.Compression;

// 32-bit compression: 12 bytes/vert (3 x int32). Truncation, not rounding.
// RW: ClusteredMeshCluster::SetVertex VERTICES_32BIT_COMPRESSED (rwcclusteredmeshcluster.cpp:284-298)
public static class SerializeCluster32Bit
{
    public static byte[] Serialize(IReadOnlyList<Vector3> verts, float granularity)
    {
        if (verts == null || verts.Count == 0)
            return Array.Empty<byte>();

        var buffer = new byte[verts.Count * 12];
        var span = buffer.AsSpan();
        for (int i = 0; i < verts.Count; i++)
        {
            var v = verts[i];
            int xVal = (int)(v.X / granularity);
            int yVal = (int)(v.Y / granularity);
            int zVal = (int)(v.Z / granularity);
            int baseOff = i * 12;
            BinaryPrimitives.WriteInt32BigEndian(span.Slice(baseOff), xVal);
            BinaryPrimitives.WriteInt32BigEndian(span.Slice(baseOff + 4), yVal);
            BinaryPrimitives.WriteInt32BigEndian(span.Slice(baseOff + 8), zVal);
        }
        return buffer;
    }
}
