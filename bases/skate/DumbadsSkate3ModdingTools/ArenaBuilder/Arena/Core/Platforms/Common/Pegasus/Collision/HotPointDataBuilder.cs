using System.Numerics;
using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// HotPointData, RWOBJECTTYPE_HOTPOINTDATA (0x00EB001E). Attach / "hot" points on a DMO (grind pivots,
// grab anchors, mount points).
//
// Struct (Skate 2 IDA pegasus::tHotPointData, 8 B):
// m_uiNumHotPoints u32 @0x00
// m_HotPoints ptr @0x04 -> element array
// Element (pegasus::tHotPoint, 112 B): m_Transform Matrix44Affine @0x00 (64 B), m_BBox tAABB @0x40
// (32 B), m_eType u32 @0x60, then 12 B pad to 16-align the next element. tHotPoint is POD (no internal
// pointers) so on serialize only the single m_HotPoints base pointer is relativized (no per-element
// Unfix in the xex).
//
// All pointer fields written as relative byte offsets within the object (0 = NULL), the on-disk
// "Unfix" form; the runtime's tHotPointData fixup rebases them on load.
//
public static class HotPointDataBuilder
{
    // One hot point. Transform is row-major (translation in row 3).
    public readonly record struct HotPoint(Matrix4x4 Transform, Vector3 BBoxMin, Vector3 BBoxMax, uint Type);

    private const int HeaderSize = 0x10;   // 8 B fields + 8 B pad, 16-align element array
    private const int ElementSize = 112;

    // Minimal valid object: no hot points. 8 bytes (num=0, ptr=NULL).
    public static byte[] BuildEmpty() => new byte[8];

    public static byte[] Build(IReadOnlyList<HotPoint>? hotPoints)
    {
        if (hotPoints == null || hotPoints.Count == 0)
            return BuildEmpty();

        var blob = new List<byte>(HeaderSize + hotPoints.Count * ElementSize);
        blob.AddRange(BeU32((uint)hotPoints.Count)); // m_uiNumHotPoints
        blob.AddRange(BeU32(HeaderSize));            // m_HotPoints -> rel offset 0x10
        blob.AddRange(BeU32(0));                     // pad
        blob.AddRange(BeU32(0));                     // pad (16-align)

        foreach (var hp in hotPoints)
        {
            WriteMatrix44(blob, hp.Transform);         // +0x00 (64)
            WriteAabb(blob, hp.BBoxMin, hp.BBoxMax);   // +0x40 (32)
            blob.AddRange(BeU32(hp.Type));             // +0x60 m_eType (4)
            blob.AddRange(BeU32(0));                   // +0x64 pad
            blob.AddRange(BeU32(0));                   // +0x68 pad
            blob.AddRange(BeU32(0));                   // +0x6C pad, 112
        }
        return blob.ToArray();
    }

    // Row-major 4x4 affine transform, big-endian (16 floats). Shared with tDMO/tGrab.
    internal static void WriteMatrix44(List<byte> blob, Matrix4x4 m)
    {
        blob.AddRange(BeF32(m.M11)); blob.AddRange(BeF32(m.M12)); blob.AddRange(BeF32(m.M13)); blob.AddRange(BeF32(m.M14));
        blob.AddRange(BeF32(m.M21)); blob.AddRange(BeF32(m.M22)); blob.AddRange(BeF32(m.M23)); blob.AddRange(BeF32(m.M24));
        blob.AddRange(BeF32(m.M31)); blob.AddRange(BeF32(m.M32)); blob.AddRange(BeF32(m.M33)); blob.AddRange(BeF32(m.M34));
        blob.AddRange(BeF32(m.M41)); blob.AddRange(BeF32(m.M42)); blob.AddRange(BeF32(m.M43)); blob.AddRange(BeF32(m.M44));
    }

    // tAABB: min(x,y,z,0) then max(x,y,z,0), big-endian (8 floats, 32 B).
    internal static void WriteAabb(List<byte> blob, Vector3 min, Vector3 max)
    {
        blob.AddRange(BeF32(min.X)); blob.AddRange(BeF32(min.Y)); blob.AddRange(BeF32(min.Z)); blob.AddRange(BeF32(0f));
        blob.AddRange(BeF32(max.X)); blob.AddRange(BeF32(max.Y)); blob.AddRange(BeF32(max.Z)); blob.AddRange(BeF32(0f));
    }
}
