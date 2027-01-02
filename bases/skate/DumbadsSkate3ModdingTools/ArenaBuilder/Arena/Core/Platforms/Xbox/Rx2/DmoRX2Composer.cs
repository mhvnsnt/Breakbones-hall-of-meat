using Arena.Platforms.Common;
using Arena.Format;

namespace Arena.Platforms.Xbox.Rx2;

//
// Assembles a Skate 3 DMO model .rx2: one merged RW4 arena carrying graphics, collision, gameplay
// (DMOData / EmbeddedData / HotPoint / Spline / Grab) and physics (AssemblyDefinition / BitTable /
// Assembly) objects together. Unlike the mesh and collision paths (each their own arena), a DMO is
// one arena; this composer orders the objects the way stock DMOs do and hands the set to
// GeneralArenaBuilder.
//
// Object order, base-resource layout and header flags from stock dmo_barriers / dmo_misc .rx2
// (verified 25-object dictionary): the two graphics BaseResources are deferred to the base-resource
// region at main_base (mesh-style layout), header 0x44 = main_base.
//
// Low-level object-list entry point (also used by the round-trip byte-diff audit). Higher-level
// GLB-to-DMO orchestration that produces these objects from mesh + collision pipelines lives above
// Arena (needs the Mesh and Collision projects).
//
public static class DmoRX2Composer
{
    // Canonical stock DMO object order, by RW type id, for reference/validation.
    public static readonly uint[] StockObjectOrder =
    {
        RwTypeIds.VersionData,      // 0
        RwTypeIds.RenderMaterialData, // 1
        RwTypeIds.DmoData,          // 2
        RwTypeIds.InstanceData,     // 3
        0x00010031u,                // 4  (graphics VB/IB data pool, X360 BaseResource)
        RwTypeIds.VertexBuffer,     // 5
        0x00010031u,                // 6  (X360 BaseResource)
        RwTypeIds.IndexBuffer,      // 7
        RwTypeIds.RenderOptiMeshData, // 8
        RwTypeIds.VertexDescriptor, // 9
        RwTypeIds.MeshHelper,       // 10
        RwTypeIds.RenderModelData,  // 11
        RwTypeIds.EmbeddedData,     // 12
        RwTypeIds.HotPointData,     // 13
        RwTypeIds.SplineData,       // 14
        RwTypeIds.GrabData,         // 15
        RwTypeIds.CollisionModelData, // 16
        RwTypeIds.Volume,           // 17
        RwTypeIds.SimpleMappedArray,// 18
        RwTypeIds.ClusteredMesh,    // 19
        RwTypeIds.SimpleMappedArray,// 20  (second: physics box proxy)
        0x00040007,                 // 21 AssemblyDefinition
        RwTypeIds.BitTable,         // 22
        0x00040006,                 // 23 Assembly
        RwTypeIds.TableOfContents,  // 24
    };

    //
    // Compose a DMO arena spec from an explicit, ordered object list (stock order, StockObjectOrder).
    // The TOC object must already be present in objects; tocSpec is spec metadata only.
    //
    public static ArenaSpec Compose(
        uint arenaId,
        IReadOnlyList<ArenaObjectSpec> objects,
        uint[] typeRegistry,
        ArenaTocSpec tocSpec,
        ArenaSubrefSpec? subrefs)
    {
        ArgumentNullException.ThrowIfNull(objects);
        ArgumentNullException.ThrowIfNull(typeRegistry);
        ArgumentNullException.ThrowIfNull(tocSpec);

        return new ArenaSpec
        {
            ArenaId = arenaId,
            Objects = objects,
            TypeRegistry = typeRegistry,
            Toc = tocSpec,
            Subrefs = subrefs,
            // DMO shares the mesh base-resource layout: graphics BaseResources live in the
            // base-resource pool at main_base, header 0x44 = main_base (not file size).
            DeferBaseResourceLayout = true,
            UseFileSizeAt0x44 = false,
            DictRelocIsZero = true,
            HeaderTypeIdAt0x70 = 1,
            // Stock DMOs place the dictionary immediately after the TOC on a 4-byte boundary, and the
            // base-resource pool immediately after the subref dictionary (no 16-byte pad).
            DictAlignment = 4,
            PadBeforeBaseResources = false,
        };
    }

    // Write a composed DMO spec to an x360 .rx2 byte stream.
    public static void Write(ArenaSpec spec, Stream output, string? label = null) =>
        GeneralArenaBuilder.Write(spec, output, ArenaPlatform.Xbox360, label);
}
