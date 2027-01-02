using Arena.Format;
using Arena.Texture.Dds;
using Arena.Texture.RenderWare;
using System.Buffers.Binary;

namespace Arena.Texture;

//
// Composes ArenaSpec for a single-texture PS3 PSG from DDS input and texture GUID.
// Object order: BaseResource, Texture, TableOfContents, VersionData (dict order; file layout uses DeferBaseResourceLayout).
//
public static class TexturePsgComposer
{
    private const int VersionDataSizeTexture = 8;

    // Composes a full texture ArenaSpec (one texture per PSG).
    // ddsInput: Parsed DDS (payload at offset 128).
    // textureGuid: TOC m_uiGuid and name; must match mesh material channel GUID.
    // tocName: TOC name string override (e.g. "milkfactory.Texture"). Null defaults to
    // "0x{guid}.Texture". Real DLC uses "{basename}.Texture".
    // versionDataRevision: Overrides VersionDataRevision (use VersionDataRevisionFeLocation for FE .rps3).
    public static ArenaSpec Compose(
        DdsTextureInput ddsInput,
        ulong textureGuid,
        string? tocName = null,
        uint? versionDataRevision = null)
    {
        if (ddsInput == null)
            throw new ArgumentNullException(nameof(ddsInput));

        byte[] baseResourceData = ddsInput.Payload;
        byte[] textureObject = TextureRwBuilder.Build(ddsInput);
        byte[] tocObject = TextureTocBuilder.Build(textureGuid, tocName);
        byte[] versionData = BuildVersionData(versionDataRevision);

        // Match real texture dump offsets:
        // Texture @ 0x15C (4-byte aligned), TOC @ 0x190 (16-byte aligned), VersionData @ 0x1E0 (16-byte aligned).
        var objects = new List<ArenaObjectSpec>
        {
            new(baseResourceData, TexturePsgConstants.TypeIdBaseResource) { Alignment = 4 },
            new(textureObject, TexturePsgConstants.TypeIdTexture) { Alignment = 4 },
            new(tocObject, TexturePsgConstants.TypeIdTableOfContents) { Alignment = 16 },
            new(versionData, TexturePsgConstants.TypeIdVersionData) { Alignment = 16 }
        };

        uint arenaId = ArenaUniqueIdAllocator.AcquireArenaId(ComputeArenaId((uint)baseResourceData.Length, textureGuid));

        var tocSpec = new ArenaTocSpec
        {
            Entries = new List<ArenaTocEntry> { new ArenaTocEntry((uint)(0x14 + 0x18), textureGuid, TexturePsgConstants.TocEntryTypeTexture, TexturePsgConstants.TocEntryObjectPointer) },
            TypeMap = Array.Empty<(uint, uint)>()
        };

        return new ArenaSpec
        {
            ArenaId = arenaId,
            Objects = objects,
            TypeRegistry = TexturePsgConstants.TextureTypeRegistry,
            Toc = tocSpec,
            Subrefs = null,
            HeaderTypeIdAt0x70 = 0x80,
            UseFileSizeAt0x44 = false,
            DictRelocIsZero = true,
            DeferBaseResourceLayout = true,
            CompactTextureSectionLayout = true
        };
    }

    private static byte[] BuildVersionData(uint? revisionOverride)
    {
        var buf = new byte[VersionDataSizeTexture];
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(0, 4), TexturePsgConstants.VersionDataVersion);
        uint rev = revisionOverride ?? TexturePsgConstants.VersionDataRevision;
        BinaryPrimitives.WriteUInt32BigEndian(buf.AsSpan(4, 4), rev);
        return buf;
    }

    private static uint ComputeArenaId(uint payloadSize, ulong guid)
    {
        uint lo = (uint)(guid & 0xFFFFFFFF);
        uint hi = (uint)(guid >> 32);
        return (payloadSize ^ lo) + hi;
    }
}
