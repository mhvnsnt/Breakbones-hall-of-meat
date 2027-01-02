namespace Arena.Platforms.Xbox;

//
// x360 renderengine::VertexFormat enum (hash codes).
// 32-bit hashes stored in VertexDescriptor::Element.format at +0x04 of each 16-byte Element.
// Resolved at load by VertexFormatGetStride (sk82_na_zd.xex @ 0x830c81a4): hash to byte stride
// for the Xenos vertex fetch unit.
// Values from the engine asFormat[] hash-to-name table (sk82_na_zd.xex @ 0x8363d2f8),
// live-validated 2026-06-18 vs running-game vertex decls (skate3recomp capture): FLOAT3,
// FLOAT16_2, FLOAT16_4, SHORT2N, SHORT4N, DEC3N_V match in-game meshes. Earlier half/short values
// were wrong (live-disproven), now corrected; [unv] = in engine table but not yet seen live.
// docs/X360_Port_Deltas.md §4 has the full enumeration.
//
public static class XboxVertexFormat
{
    // renderengine::VertexFormat hashes from the asFormat[] table (sk82_na_zd.xex @ 0x8363d2f8).
    // [LIVE] = confirmed 2026-06-18 vs running-game vertex decls (skate3recomp capture);
    // [unv] = in engine table but not yet seen live. Prior half/short values were wrong
    // (live-disproven); unused by the builder (BuildStaticMeshLayout uses only FLOAT3 + DEC3N_V)
    // so nothing shipped broke, but misleading. Component-count is in the high prefix
    // (0x002C=<=2-comp, 0x002A=3-comp, 0x001A=4-comp), not byte size.

    // Float (size in trailing comment)
    public const uint FLOAT1     = 0x002C83A4; // 4  [unv]
    public const uint FLOAT2     = 0x002C23A5; // 8  [unv] 2x float32
    public const uint FLOAT3     = 0x002A23B9; // 12 [LIVE] POSITION + DLC diffuse TEX0
    public const uint FLOAT4     = 0x001A23A6; // 16 [unv]

    // Half-precision float
    public const uint FLOAT16_2  = 0x002C235F; // 4  [LIVE] stock/old-DLC TEX0/TEX1 UV
    public const uint FLOAT16_4  = 0x001A2360; // 8  [LIVE] stock TEX0 UV

    // Signed short
    public const uint SHORT2     = 0x002C2359; // 4  [unv]
    public const uint SHORT4     = 0x001A235A; // 8  [unv]
    public const uint SHORT2N    = 0x002C2159; // 4  [LIVE] stock TEX1
    public const uint SHORT4N    = 0x001A215A; // 8  [LIVE] DLC TEX1 lm/norm (i16x4)

    // Unsigned short
    public const uint USHORT2N   = 0x002C2059; // 4  [unv]
    public const uint USHORT4N   = 0x001A205A; // 8  [unv]

    // Bytes
    public const uint D3DCOLOR   = 0x00182886; // 4  [unv]
    public const uint UBYTE4     = 0x001A2286; // 4  [unv] bone indices
    public const uint UBYTE4N    = 0x001A2086; // 4  [unv] weights
    public const uint BYTE4N     = 0x001A2106; // 4  [unv] not in engine asFormat[] table, keep skeptical

    // Packed 3-component
    public const uint UDEC3      = 0x002A2287; // 4  [unv]
    public const uint DEC3N      = 0x002A2187; // 4  [unv]
    public const uint DEC3N_V    = 0x002A2190; // 4  [LIVE] TANGENT (engine asFormat name: HEND3N)

    // byte stride for a VertexFormat hash. Mirrors renderengine::VertexFormatGetStride
    // for the formats above.
    public static int GetStride(uint vertexFormatHash) => vertexFormatHash switch
    {
        FLOAT1 or FLOAT16_2 or SHORT2 or SHORT2N or USHORT2N or
        D3DCOLOR or UBYTE4 or UBYTE4N or BYTE4N or
        UDEC3 or DEC3N or DEC3N_V => 4,

        FLOAT2 or FLOAT16_4 or SHORT4 or SHORT4N or USHORT4N => 8,

        FLOAT3 => 12,

        FLOAT4 => 16,

        _ => throw new ArgumentException($"Unknown VertexFormat hash 0x{vertexFormatHash:X8}", nameof(vertexFormatHash))
    };
}

//
// x360 D3DDECLUSAGE enum. Value stored in VertexDescriptor::Element.usage byte at element +0x09.
//
public static class XboxDeclUsage
{
    public const byte POSITION     = 0;
    public const byte BLENDWEIGHT  = 1;
    public const byte BLENDINDICES = 2;
    public const byte NORMAL       = 3;
    public const byte PSIZE        = 4;
    public const byte TEXCOORD     = 5;
    public const byte TANGENT      = 6;
    public const byte BINORMAL     = 7;
    public const byte COLOR        = 10;
    public const byte FOG          = 11;
}
