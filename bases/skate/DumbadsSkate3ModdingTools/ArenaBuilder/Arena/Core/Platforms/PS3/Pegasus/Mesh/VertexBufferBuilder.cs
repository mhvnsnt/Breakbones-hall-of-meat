using System.Buffers.Binary;

namespace Arena.Platforms.Ps3.Pegasus.Mesh;

//
// VertexBuffer object (0x000200EA). PS3 layout.
// Real mesh + glbtopsg layout:
// +0x00 baseResourceIndex, +0x04 zero/padding, +0x08 bufferSize, +0x0C flags (usually 0).
//
public static class VertexBufferBuilder
{
    //
    // Builds VertexBuffer structure. baseResourceDictIndex = dictionary index of BaseResource entry.
    //
    public static byte[] Build(uint baseResourceDictIndex, uint bufferSize, uint flags = 0)
    {
        var buf = new byte[0x10];
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(0, 4), baseResourceDictIndex);
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(4, 4), 0); // Reserved / zero in real meshes.
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(8, 4), bufferSize);
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(12, 4), flags);
        return buf;
    }
}

