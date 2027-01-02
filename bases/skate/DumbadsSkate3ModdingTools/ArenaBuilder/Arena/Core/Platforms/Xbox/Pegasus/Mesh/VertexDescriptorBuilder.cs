using System.Buffers.Binary;

namespace Arena.Platforms.Xbox.Pegasus.Mesh;

//
// x360 VertexDescriptor object (RW type 0x000200E9), variable-length form mirroring runtime
// renderengine::VertexDescriptor (sk82_na_zd.xex, IDA-verified).
//
// Layout: 16 B header + N x 16 B element records + N x 1 B per-stream strides.
//
// Header (16 B):
// +0x00  m_d3dVertexDeclaration (D3DVertexDeclaration*): NULL on disk, engine creates
// +0x04  m_typesFlags (u32): bitmask of element.type values
// +0x08  m_numElements (u16)
// +0x0A  m_refCount (i16)
// +0x0C  m_instanceStreams (u16)
// +0x0E  m_pad0 (u16)
//
// Element (16 B each, from +0x10):
// +0x00  stream      (u16)
// +0x02  offset      (u16): byte offset of attribute within vertex
// +0x04  format      (u32): VertexFormat hash (XboxVertexFormat)
// +0x08  method      (u8)
// +0x09  usage       (u8): D3DDECLUSAGE (XboxDeclUsage)
// +0x0A  usageIndex  (u8)
// +0x0B  type        (u8): Pegasus element-type code (0=XYZ, 8=TEX0, 14=TANGENT, ...)
// +0x0C  elementClass(u32)
//
// Engine load (VertexDescriptor::Initialize @ 0x830cb460, decompiled):
// zeros the 32 B header alloc; iterates Parameters.elements[0..15], skipping format==0xFFFFFFFF;
// recomputes m_typesFlags as OR(1 << element.type); falls back to elementTypeParamsTable for
// usage/usageIndex when those bytes are 0xFF (builder writes explicit values so untriggered);
// calls CreateD3DObject to build the D3DVertexDeclaration.
//
// docs/X360_Port_Deltas.md §4.
//
public static class VertexDescriptorBuilder
{
    // One vertex attribute. Mirrors renderengine::VertexDescriptor::Element.
    public readonly record struct Element(
        ushort Stream,
        ushort Offset,
        uint Format,
        byte Method,
        byte Usage,
        byte UsageIndex,
        byte Type,
        uint ElementClass = 1);

    //
    // Builds the variable-length VertexDescriptor. strides is one byte per used stream (usually a
    // single entry). instanceStreams is the bitmask of streams supplying per-instance data (usually
    // 0 for static meshes; element method == 2 triggers it at load).
    //
    public static byte[] Build(
        IReadOnlyList<Element> elements,
        IReadOnlyList<byte> strides,
        ushort instanceStreams = 0)
    {
        if (elements is null || elements.Count == 0)
            throw new ArgumentException("At least one element required.", nameof(elements));
        if (elements.Count > 16)
            throw new ArgumentException("VertexDescriptor::Parameters.elements is capped at 16.", nameof(elements));
        if (strides is null || strides.Count == 0)
            throw new ArgumentException("At least one stride byte required.", nameof(strides));

        // Layout: 16 B header + N*16 B elements + N stride bytes.
        // Stride bytes follow the element array; engine reads strides[0..numElements) per
        // VertexDescriptor::Initialize loop @ 0x830cb678 (r28 = params + 0x100,
        // strides start at +0x100 of the Parameters struct).
        int size = 16 + elements.Count * 16 + strides.Count;
        var buf = new byte[size];
        var s = buf.AsSpan();

        // Header.
        // 0x00 m_d3dVertexDeclaration NULL (engine creates at load).
        // 0x04 m_typesFlags precompute OR(1 << element.type) for diff parity with stock.
        uint typesFlags = 0;
        foreach (var e in elements) typesFlags |= 1u << e.Type;
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0x04, 4), typesFlags);

        BinaryPrimitives.WriteUInt16BigEndian(s.Slice(0x08, 2), (ushort)elements.Count); // m_numElements
        BinaryPrimitives.WriteInt16BigEndian (s.Slice(0x0A, 2), 1);                       // m_refCount
        BinaryPrimitives.WriteUInt16BigEndian(s.Slice(0x0C, 2), instanceStreams);         // m_instanceStreams
        // 0x0E m_pad0 zero-init.

        // Elements at +0x10.
        for (int i = 0; i < elements.Count; i++)
        {
            int off = 0x10 + i * 16;
            var e = elements[i];
            BinaryPrimitives.WriteUInt16BigEndian(s.Slice(off + 0x00, 2), e.Stream);
            BinaryPrimitives.WriteUInt16BigEndian(s.Slice(off + 0x02, 2), e.Offset);
            BinaryPrimitives.WriteUInt32BigEndian(s.Slice(off + 0x04, 4), e.Format);
            s[off + 0x08] = e.Method;
            s[off + 0x09] = e.Usage;
            s[off + 0x0A] = e.UsageIndex;
            s[off + 0x0B] = e.Type;
            BinaryPrimitives.WriteUInt32BigEndian(s.Slice(off + 0x0C, 4), e.ElementClass);
        }

        // Strides (1 byte per stream).
        int strideOff = 0x10 + elements.Count * 16;
        for (int i = 0; i < strides.Count; i++)
            s[strideOff + i] = strides[i];

        return buf;
    }

    //
    // TEX1 / lm_norm vertex-format hash. i16x4 slot stock BlackBoxPark cPres meshes use
    // (observed format 0x001A215A, not the plain SHORT4 0x001A22DA). MeshVertexPacker packs the
    // lightmap-UV + normal like stock, so we use stock's exact hash to decode it.
    //
    private const uint Tex1LmNorm = 0x001A215Au;

    //
    // Builds the static-mesh VertexDescriptor for the layout this builder emits:
    // Position FLOAT3 @0, TEX0 diffuse-UV FLOAT3 @12, TEX1/lm_norm i16x4 (SHORT4N) @24, TANGENT
    // DEC3N_V @32, stride 36. Diffuse UVs are full-precision FLOAT3 (U,V,0): Xenos has no 8-byte
    // 2xfloat32 UV format, so FLOAT3 (12 B) is the smallest verified float layout (live-confirmed:
    // POSITION uses the same FLOAT3 hash 0x002A23B9). MeshVertexPacker produces shared stride-32
    // (float2 TEX0) data; MeshRX2Composer re-packs to this stride-36 layout for X360. The descriptor
    // must describe the real vertex data; a wrong stride makes the GPU walk every vertex at the wrong
    // offset (garbage).
    //
    // Live capture 2026-06-18: older maps use a compact stride-28 layout (TEX0 FLOAT16_2 @12,
    // TEX1 SHORT4N @16, TANGENT @24). Those still render (half-precision UVs); rebuild with this
    // builder for full-precision FLOAT3 UVs.
    //
    public static byte[] BuildStaticMeshLayout()
    {
        // Diffuse TEX0 is FLOAT3 (U,V,0), full-precision float UVs. Engine maps the format hash from
        // the declaration (proven: changing the hash changes how the GPU reads the bytes), and FLOAT3
        // (0x002A23B9) is a recognized format (stock POSITION uses it). Shader reads TEXCOORD0.xy = U,V.
        // Padded to 3 floats because Xenos has no 8-byte 2xfloat32 UV format (stock UVs are all
        // half2/half4); 12 bytes is the smallest verified float layout. MeshRX2Composer re-packs the
        // shared stride-32 (float2 TEX0) data to this stride-36 layout for X360 only.
        const byte stride = 36;
        var elements = new[]
        {
            new Element(0, 0,  XboxVertexFormat.FLOAT3,  0, XboxDeclUsage.POSITION, 0, 1),   // Position @0
            new Element(0, 12, XboxVertexFormat.FLOAT3,  0, XboxDeclUsage.TEXCOORD, 0, 6),   // TEX0 diffuse UV FLOAT3 (U,V,0) @12
            new Element(0, 24, Tex1LmNorm,               0, XboxDeclUsage.TEXCOORD, 1, 7),   // TEX1 lm_norm i16x4 @24
            new Element(0, 32, XboxVertexFormat.DEC3N_V, 0, XboxDeclUsage.TANGENT,  0, 21),  // Tangent dec3n @32
        };
        return Build(elements, new byte[] { stride, stride, stride, stride });
    }

    //
    // Builds the compact DMO vertex descriptor, byte-for-byte the layout stock object-dropper DMOs
    // ship (decoded from the stock "cardboard box" cube DMO, rx2 0x000196b503e38707):
    // Position FLOAT16_4 @0 (usage POSITION, type 1),
    // TEX0 UV FLOAT16_2 @8 (usage TEXCOORD, type 6),
    // Binormal DEC3N_V @12 (usage BINORMAL, type 22),
    // Tangent  DEC3N_V @16 (usage TANGENT,  type 21),
    // stride 20.
    //
    // Differs from BuildStaticMeshLayout (stride 36, full-float position + FLOAT3 diffuse UV +
    // lm_norm SHORT4N). DMOs have no explicit NORMAL element; the shader reconstructs it from
    // cross(tangent, binormal), so both DEC3N slots must be present and consistent. Emitting the
    // static-mesh layout for a DMO makes the runtime read the vertex stream at the wrong stride
    // (36 vs 20), leaving the index-buffer base-resource page unbound, memcpy AV to guest 0x20000
    // during dropper model instantiation. Arena.Build.DmoModelBuilder packs matching stride-20
    // vertices.
    //
    public static byte[] BuildDmoLayout()
    {
        const byte stride = 20;
        var elements = new[]
        {
            new Element(0, 0,  XboxVertexFormat.FLOAT16_4, 0, XboxDeclUsage.POSITION, 0, 1),   // Position FLOAT16_4 @0
            new Element(0, 8,  XboxVertexFormat.FLOAT16_2, 0, XboxDeclUsage.TEXCOORD, 0, 6),   // TEX0 UV FLOAT16_2 @8
            new Element(0, 12, XboxVertexFormat.DEC3N_V,   0, XboxDeclUsage.BINORMAL, 0, 22),  // Binormal dec3n @12
            new Element(0, 16, XboxVertexFormat.DEC3N_V,   0, XboxDeclUsage.TANGENT,  0, 21),  // Tangent  dec3n @16
        };
        return Build(elements, new byte[] { stride, stride, stride, stride });
    }
}
