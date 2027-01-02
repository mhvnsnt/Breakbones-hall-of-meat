using System.Buffers.Binary;

namespace Arena.Platforms.Xbox.Pegasus.Mesh;

//
// x360 VertexBuffer object (RW type 0x000200EA), 40-byte form mirroring runtime
// renderengine::VertexBuffer (sk82_na_zd.xex, IDA-verified).
//
// Layout:
// +0x00..0x17  D3DResource (24 B): Common/RefCount/Fence/ReadFence/Identifier/BaseFlush
// +0x18..0x1F  GPUVERTEX_FETCH_CONSTANT (8 B): Xenos fetch register pair
// +0x20        m_bufferSize (u32): raw vertex data byte count
// +0x24        m_type       (u32): usually 0
//
// Engine load (VertexBuffer::Initialize @ 0x830cafb8, decompiled): zeros the 40 B image, writes
// Common=1, RefCount=1, BaseFlush=0xFFFF0000, Format.dword[0]|=3, calls XGSetVertexBufferHeader,
// then reads m_bufferSize and m_type from the trailing 8 B as Parameters.
// Leading 32 B are clobbered; disk values there are template-only.
//
// Builder writes template constants matching stock for diff parity; only +0x20 (bufferSize) and
// +0x24 (type) carry meaningful Parameters.
//
// docs/X360_Port_Deltas.md §2.
//
public static class VertexBufferBuilder
{
    //
    // Builds 40-byte x360 VertexBuffer. bufferSize is raw vertex data byte count
    // (numVertices * stride). type is the runtime usage type (default 0,
    // renderengine::VertexBuffer::Type). fetchConstant0 overrides the +0x18 fetch-constant
    // dword[0]: null uses the static-mesh formula, or pass a fixed value (DMO arenas require 0x13;
    // the engine reads it from disk for dropper DMOs, see below).
    //
    public static byte[] Build(uint bufferSize, uint type = 0, int meshIndex = 0, uint? fetchConstant0 = null)
    {
        var buf = new byte[0x28];
        var s = buf.AsSpan();

        // D3DResource template (engine overwrites at load, but stock files carry these).
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x00, 4), 1u);          // Common
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x04, 4), 1u);          // ReferenceCount
        // 0x08..0x13: Fence, ReadFence, Identifier zero (new byte[] init).
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x14, 4), 0xFFFF0000u); // BaseFlush

        // GPUVERTEX_FETCH_CONSTANT dword[0]. Not inert: game reads this from disk and it drives how
        // the GPU fetches the vertex stream. Two regimes, confirmed in-game:
        //   Static DIST meshes: deterministic 0x0F + 0x1C*meshIndex (verified 0x0F/0x2B/0x47/...
        //     across stock arenas). Render correctly with the formula.
        //   Dropper DMOs: fixed 0x13, independent of buffer size or mesh index (verified across 12
        //     stock DMO rx2). Writing 0x0F instead of 0x13 made our custom cube render as a stretched
        //     strip (~100h bug); patching a built cube's +0x18 to 0x13 fixed the render.
        // DmoModelBuilder passes fetchConstant0: 0x13 for DMO VBs; static path leaves it null.
        uint fetch0 = fetchConstant0 ?? (uint)(0x0F + meshIndex * 0x1C);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x18, 4), fetch0);

        // dword[1] (GLBtoRX2 line 930-942): bit[28] VB flag, bits[1:0] Type=2, bits[29:2] size.
        // Stock VB (size 0x1E0) = 0x100001E2; we emit the same (was 0x100001E0, missing Type=2).
        // Parity only: XGSetVertexBufferHeader@0x83138708 zeros the image and rewrites
        // dword[1] = Length&0x3FFFFFC | 0x10000002 from runtime args, so the on-disk value is
        // don't-care. Kept identical to stock for clean diffs; not the render fix.
        uint fetch1 = 0x10000002u | ((bufferSize + 2) & 0x2FFFFFFCu);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x1C, 4), fetch1);

        // Parameters: the only fields the engine reads from disk before zeroing the runtime alloc.
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x20, 4), bufferSize);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x24, 4), type);

        return buf;
    }
}
