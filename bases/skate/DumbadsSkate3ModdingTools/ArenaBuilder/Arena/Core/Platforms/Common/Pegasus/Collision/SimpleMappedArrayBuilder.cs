using System.Numerics;
using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// SimpleMappedArray, RWCOBJECTTYPE_SIMPLEMAPPEDARRAY (0x00080002). The rigid-body / dynamics collision
// proxy of a DMO: a small set of oriented box volumes approximating the same solid the character
// controller sees as a ClusteredMesh. Dynamics (the placed Dmo::Body) collides against these boxes.
//
// Layout (Skate 2 IDA rw::collision::SimpleMappedArray = MappedArray = Aggregate(48 B) + m_volumes ptr
// + 12 B pad; 64 B header):
// @0x00 m_AABB: min(x,y,z,0) then max(x,y,z,0) (32 B)
// @0x20 m_vTable u32 = 0 (fixed at load), m_numTagBits, m_numVolumes, pad
// @0x30 m_volumes = rel offset 0x40, then 12 B pad
// @0x40 N x rw::collision::Volume (96 B)
// Volume (96 B): transform Matrix44Affine @0x00 (rows 0..2 = box local axes in parent space, row 3 =
// box centre, slot [3]=0), vTable u32 @0x40 holds the volume type on disk (BOX=4; fixed to a vtable ptr
// at load), box half-extents float3 @0x44, radius @0x50 (0 for box), groupID @0x54, surfaceID @0x58,
// m_flags @0x5C.
// Port of collision_writer.py build_box_mapped_array / _pack_volume.
//
public static class SimpleMappedArrayBuilder
{
    private const uint VolumeTypeBox = 4;
    private const int HeaderSize = 0x40;
    private const int VolumeSize = 96;

    // An oriented box in object space. Axes are unit vectors; HalfExtents are
    // half-lengths along each axis. Use AxisAligned for the common AABB case.
    public readonly record struct Box(Vector3 AxisU, Vector3 AxisV, Vector3 AxisW, Vector3 Center, Vector3 HalfExtents)
    {
        public static Box AxisAligned(Vector3 center, Vector3 halfExtents) =>
            new(new Vector3(1, 0, 0), new Vector3(0, 1, 0), new Vector3(0, 0, 1), center, halfExtents);
    }

    //
    // Build the SimpleMappedArray from oriented boxes. bboxMin/bboxMax is the aggregate AABB (whole
    // solid). surfaceId/groupId/flags match the ClusteredMesh surface.
    //
    public static byte[] Build(
        IReadOnlyList<Box> boxes,
        Vector3 bboxMin,
        Vector3 bboxMax,
        uint surfaceId = 290,
        uint groupId = 0,
        uint volumeFlags = 1)
    {
        if (boxes == null || boxes.Count == 0)
            throw new ArgumentException("SimpleMappedArray needs at least one box.", nameof(boxes));

        int n = boxes.Count;
        var blob = new List<byte>(HeaderSize + n * VolumeSize);

        // Aggregate header (64 B)
        blob.AddRange(BeF32(bboxMin.X)); blob.AddRange(BeF32(bboxMin.Y)); blob.AddRange(BeF32(bboxMin.Z)); blob.AddRange(BeF32(0f));
        blob.AddRange(BeF32(bboxMax.X)); blob.AddRange(BeF32(bboxMax.Y)); blob.AddRange(BeF32(bboxMax.Z)); blob.AddRange(BeF32(0f));
        blob.AddRange(BeU32(0));                    // m_vTable (fixed at load)
        blob.AddRange(BeU32(NumTagBits(n)));        // m_numTagBits
        blob.AddRange(BeU32((uint)n));              // m_numVolumes
        blob.AddRange(BeU32(0));                    // pad
        blob.AddRange(BeU32(HeaderSize));           // m_volumes -> rel offset 0x40
        blob.AddRange(BeU32(0)); blob.AddRange(BeU32(0)); blob.AddRange(BeU32(0)); // 12 B pad

        // Volume array (96 B each)
        foreach (var b in boxes)
        {
            // transform: rows = box axes, row 3 = centre (slot [3] = 0 in stock)
            WriteRow(blob, b.AxisU, 0f);
            WriteRow(blob, b.AxisV, 0f);
            WriteRow(blob, b.AxisW, 0f);
            WriteRow(blob, b.Center, 0f);
            blob.AddRange(BeU32(VolumeTypeBox));                          // @0x40 vTable = type (BOX)
            blob.AddRange(BeF32(MathF.Max(b.HalfExtents.X, 1e-4f)));      // @0x44 half-extents (float3)
            blob.AddRange(BeF32(MathF.Max(b.HalfExtents.Y, 1e-4f)));
            blob.AddRange(BeF32(MathF.Max(b.HalfExtents.Z, 1e-4f)));
            blob.AddRange(BeU32(0));                                      // @0x50 radius (0 for box)
            blob.AddRange(BeU32(groupId));                               // @0x54 groupID
            blob.AddRange(BeU32(surfaceId));                            // @0x58 surfaceID
            blob.AddRange(BeU32(volumeFlags));                         // @0x5C m_flags
        }
        return blob.ToArray();
    }

    private static void WriteRow(List<byte> blob, Vector3 v, float w)
    {
        blob.AddRange(BeF32(v.X)); blob.AddRange(BeF32(v.Y)); blob.AddRange(BeF32(v.Z)); blob.AddRange(BeF32(w));
    }

    // rw::collision::Aggregate::m_numTagBits = (n+1).bit_length(): enough bits to index n
    // children plus a terminator. Matches every stock DMO aggregate (collision_writer _num_tag_bits).
    internal static uint NumTagBits(int numVolumes)
    {
        uint v = (uint)(numVolumes + 1);
        uint bits = 0;
        while (v > 0) { bits++; v >>= 1; }
        return bits;
    }
}
