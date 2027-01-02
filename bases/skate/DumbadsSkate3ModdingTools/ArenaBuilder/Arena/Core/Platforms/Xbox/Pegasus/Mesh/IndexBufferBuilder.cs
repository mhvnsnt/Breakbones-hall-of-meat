using System.Buffers.Binary;

namespace Arena.Platforms.Xbox.Pegasus.Mesh;

//
// x360 IndexBuffer object (RW type 0x000200EB), 36-byte form mirroring runtime
// renderengine::IndexBuffer (sk82_na_zd.xex, IDA-verified).
//
// Layout:
// +0x00..0x17  D3DResource (24 B): Common/RefCount/Fence/ReadFence/Identifier/BaseFlush
// +0x18..0x1B  Address (u32): Xenos GPU VA; engine recomputes from base resource
// +0x1C..0x1F  Size    (u32): byte count, 16-B aligned
// +0x20        m_numIndices (u32)
//
// Engine load (IndexBuffer::Initialize @ 0x830c967c, decompiled): zeros the 36 B image, then:
// Common = (depth==32 ? 0xC0000000 : 0x20000000) | 2  (low byte D3DRTYPE_INDEXBUFFER,
// high bits depth)
// RefCount = 1; BaseFlush = 0xFFFF0000
// Address = raw data pointer (m_baseResources[2])
// Size = (numIndices * idxBytes + 15) & ~0xF
// m_numIndices = params.numIndices
// Only m_numIndices and Common.depth-bits are read from the on-disk image.
//
// docs/X360_Port_Deltas.md §3.
//
public static class IndexBufferBuilder
{
    //
    // Builds 36-byte x360 IndexBuffer. indexFormat32 selects 32-bit indices (uint) not 16-bit.
    // fetchConstant0 overrides the +0x18 fetch-constant dword: null uses the static-mesh formula,
    // or pass a fixed value (DMO arenas require 0x06; the engine reads it from disk for dropper
    // DMOs, see below).
    //
    public static byte[] Build(uint numIndices, bool indexFormat32 = false, int meshIndex = 0, uint? fetchConstant0 = null)
    {
        var buf = new byte[0x24];
        var s = buf.AsSpan();

        // D3DResource template. Common upper byte encodes depth: 0x20=16-bit, 0xC0=32-bit.
        // Low byte 0x02 = D3DRTYPE_INDEXBUFFER. Verified 0x20000002 across 3 stock IBs.
        uint common = (indexFormat32 ? 0xC0000000u : 0x20000000u) | 2u;
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x00, 4), common);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x04, 4), 1u);          // ReferenceCount
        // 0x08..0x13 zeros (Fence/ReadFence/Identifier).
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x14, 4), 0xFFFF0000u); // BaseFlush

        // Address/fetch dword. Not inert: game reads this from disk (mirrors the VertexBuffer
        // fetch-constant regime). Two cases, confirmed in-game:
        //   Static DIST meshes: deterministic 0x05 + 0x07*meshIndex (0x05/0x0C/0x13/... in stock).
        //   Dropper DMOs: fixed 0x06, independent of index count/mesh index (verified across 12
        //     stock DMO rx2). Writing 0x05 instead of 0x06 contributed to the stretched-strip render;
        //     patching a built cube's +0x18 to 0x06 (with the VB fix) fixed the render.
        // DmoModelBuilder passes fetchConstant0: 0x06 for DMO IBs; static path leaves it null.
        uint fetch0 = fetchConstant0 ?? (uint)(0x05 + meshIndex * 0x07);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x18, 4), fetch0);

        // Size = ceil(numIndices * idxBytes, 16). Engine recomputes too but stock writes it.
        uint idxBytes = indexFormat32 ? 4u : 2u;
        uint sizeBytes = (numIndices * idxBytes + 15u) & ~15u;
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x1C, 4), sizeBytes);

        // The single Parameters field read by the engine.
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x20, 4), numIndices);

        return buf;
    }
}
