namespace Arena.Format;

//
// Data-driven spec for building any PSG type. Composers (Collision, Mesh, Texture) produce it;
// GenericArenaWriter consumes it.
//
public sealed record ArenaSpec
{
    public required uint ArenaId { get; init; }
    public required IReadOnlyList<ArenaObjectSpec> Objects { get; init; }
    public required uint[] TypeRegistry { get; init; }
    public required ArenaTocSpec Toc { get; init; }

    // Null = no subrefs (e.g. texture PSG).
    public ArenaSubrefSpec? Subrefs { get; init; }

    //
    // Value written at header 0x70. Noesis uses this to distinguish PSG types:
    // 0x01 = Sim (collision), 0x10 = Mesh, 0x80 = Texture.
    // Default 1 for backward compatibility (collision).
    //
    public uint HeaderTypeIdAt0x70 { get; init; } = 1;

    //
    // When true, write file size at header 0x44 (ResourceDescriptor[0].size). Per Collision_Export
    // _fill_header: backfilled after full blob. Collision PSG requires this; mesh uses mainBase.
    // For mesh PSG, 0x44 = main_base (first BaseResource offset) per KNOWN_DATA_FROM_REAL_MESH_DUMPS.md and Blender loader.
    //
    public bool UseFileSizeAt0x44 { get; init; }

    //
    // When true, write 0 at ArenaDictEntry +0x04 (reloc field). Per Python _build_dictionary:
    // reloc = relocation type, always 0 for collision. Mesh may use ptr duplicate.
    //
    public bool DictRelocIsZero { get; init; }

    //
    // When true, write non-BaseResource objects first, then BaseResource objects.
    // Produces mesh layout: metadata at low ptrs (0x2BD8, 0x2BE8...), BaseResource data at main_base.
    // Dict order unchanged; only file layout (ptr values) changes.
    //
    public bool DeferBaseResourceLayout { get; init; }

    //
    // Uses compact texture-style section layout (manifest offsets 0x1C/0x50/0x74/0x90)
    // instead of the mesh-style 0x1C/0x128/0x14C/0x168 layout.
    // Intended for texture PSG parity with real dumps.
    //
    public bool CompactTextureSectionLayout { get; init; }

    //
    // Alignment of the dictionary start (offset after the last non-BaseResource object). Mesh and
    // collision arenas end their last object 16-aligned so 16 is a no-op; stock DMO arenas place the
    // dictionary immediately after the TOC on a 4-byte boundary. Default 16 preserves existing paths.
    // Ignored when CompactTextureSectionLayout is set (that path always uses 4).
    //
    public int DictAlignment { get; init; } = 16;

    //
    // When true (default, mesh/collision behavior), a 16-byte pad is written between the subreference
    // tables and the base-resource pool. Stock DMO arenas omit this pad (the base-resource pool starts
    // immediately after the subref dictionary, 4-aligned). Only consulted on the
    // DeferBaseResourceLayout path.
    //
    public bool PadBeforeBaseResources { get; init; } = true;
}
