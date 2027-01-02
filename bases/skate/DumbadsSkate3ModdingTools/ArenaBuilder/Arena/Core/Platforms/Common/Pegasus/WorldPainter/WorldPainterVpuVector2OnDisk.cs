using System.Buffers.Binary;

namespace Arena.Pegasus.WorldPainter;

//
// On-disk layout for rw::math::vpu::Vector2 inside pegasus::tWorldPainterQuadTreeData.
// IDA: struct rw::math::vpu::Vector2 { __vector4 mV; }  -  16 bytes per logical 2D value
// (documentation/Skate-File-Format-Documentation-main/.../Quick and Dirty IDA Export.h).
//
//
//
// WorldPainter::DoQuadTreeLookup loads both root vectors with lvx128 at pData+0 and pData+16
// (documentation/WorldPainter/8238F988). InBounds4Way then uses full 128-bit operands before child tests
// (documentation/WorldPainter/8238FB80). Lanes 0-1 are world X and world Z (horizontal plane); that is all tooling
// and tooling need for parity with the scalar reduction in
// Dumping Tools/worldpainter_lookup.py (vcmpbfp_bounds_ok on XZ only).
//
//
// Lanes 2-3 are written as <b>0f</b>: canonical clean __vector4 for unused SIMD lanes. Some retail assets contain
// tiny non-zero values there (likely exporter/register residue); they are not required for the scalar lookup path above.
//
//
public static class WorldPainterVpuVector2OnDisk
{
    // Writes one 16-byte big-endian vpu::Vector2 / __vector4 (four IEEE f32).
    public static void WriteVector4BigEndian(Span<byte> dest16, float x, float y, float z, float w)
    {
        if (dest16.Length < 16)
            throw new ArgumentException("Destination must be at least 16 bytes.", nameof(dest16));
        BinaryPrimitives.WriteSingleBigEndian(dest16.Slice(0, 4), x);
        BinaryPrimitives.WriteSingleBigEndian(dest16.Slice(4, 4), y);
        BinaryPrimitives.WriteSingleBigEndian(dest16.Slice(8, 4), z);
        BinaryPrimitives.WriteSingleBigEndian(dest16.Slice(12, 4), w);
    }

    // Horizontal XZ only; SIMD lanes 2-3 cleared (see class remarks).
    public static void WriteVectorXyZeroZw(Span<byte> dest16, float worldX, float worldZ) =>
        WriteVector4BigEndian(dest16, worldX, worldZ, 0f, 0f);

    // Writes m_RootNodeTestSubtractor and m_RootNodeHalfWidth (0x00..0x1F of the quad blob).
    public static void WriteRootPairXyZeroZw(Span<byte> dest32, float rootCenterX, float rootCenterZ, float rootHalfX, float rootHalfZ)
    {
        if (dest32.Length < 0x20)
            throw new ArgumentException("Destination must be at least 0x20 bytes.", nameof(dest32));
        WriteVectorXyZeroZw(dest32.Slice(0, 0x10), rootCenterX, rootCenterZ);
        WriteVectorXyZeroZw(dest32.Slice(0x10, 0x10), rootHalfX, rootHalfZ);
    }
}
