namespace Arena.Texture;

//
// PS3 texture PSG constants/layout, from template_Texture_psg_dumped.txt and
// real_texture_1A8211DFC2D00A95_dumped.txt.
//
public static class TexturePsgConstants
{
    // --- Arena / Dictionary ---
    // Type ID for BaseResource (PS3 texture payload).
    public const uint TypeIdBaseResource = 0x00010034;

    // Type ID for the 40-byte Texture (TextureInformationPS3) object.
    public const uint TypeIdTexture = 0x000200E8;

    // Type ID for TableOfContents in texture PSG.
    public const uint TypeIdTableOfContents = 0x00EB000B;

    // Type ID for VersionData.
    public const uint TypeIdVersionData = 0x00EB0008;

    // Texture PSG type registry, 10 types (order matches template). Indices: BaseResource=5, Texture=7, Version=8, TOC=9.
    public static readonly uint[] TextureTypeRegistry =
    {
        0x00000000, 0x00010030, 0x00010031, 0x00010032, 0x00010033, 0x00010034,
        0x00010010, 0x000200E8, 0x00EB0008, 0x00EB000B
    };

    // --- TOC entry (single texture) ---
    // Constant marker in TOC entry (observed in all texture dumps).
    public const uint TocEntryMarker = 0x9B0F1678;

    // TOC entry type for texture (cross-file lookup key).
    public const uint TocEntryTypeTexture = 0xAC462E4A;

    // m_pObject for single texture: points to ArenaDictionary Entry[1] (Texture object).
    public const uint TocEntryObjectPointer = 0x00000001;

    // --- Texture object (40 bytes, TextureInformationPS3) ---
    // Unknown word observed in all dumps (e.g. 0x0000AAE4).
    public const uint TextureRemap = 0x0000AAE4;

    // Dimension 2D.
    public const byte TextureDimension2D = 2;

    // Depth 1 for 2D textures.
    public const ushort TextureDepth2D = 1;

    // storeType observed (2).
    public const uint TextureStoreType = 2;

    // Unknown ushort at offset +0x24 in Texture object (0x5572).
    public const ushort TextureUnknown0x5572 = 0x5572;

    // --- VersionData ---
    public const uint VersionDataVersion = 0x19;
    // Default revision for world-stream / mesh texture PSGs (tooling template).
    public const uint VersionDataRevision = 0x0D;

    //
    // Revision observed on stock FE location thumbnails (e.g. Danny Way DLC_Location_Danny.rps3).
    //
    public const uint VersionDataRevisionFeLocation = 0x02;

    // --- PS3 format bytes (DDS FourCC -> PS3 format byte) ---
    public const byte FormatDxt1 = 0x86;
    public const byte FormatDxt1Alt = 0x81;
    public const byte FormatDxt3 = 0x87;
    public const byte FormatDxt5 = 0x88;
}
