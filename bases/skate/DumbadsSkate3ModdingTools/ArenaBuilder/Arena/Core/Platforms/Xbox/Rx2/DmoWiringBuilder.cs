using Arena.Format;

namespace Arena.Platforms.Xbox.Rx2;

//
// Generates the DMO arena's cross-reference wiring (subref table + TableOfContents) deterministically
// from the gameplay object counts. The correctness-critical part of a DMO; mesh/collision/grab shapes
// are just content. Decoded from stock DMOs + IDA (rw::physics::AssemblyDefinition::Serialize,
// Dmo::Body::Body, EmbeddedData atom tables); see dmo-subref-atom-wiring note. Object order/dict
// indices are the fixed stock 25-object DMO layout.
//
// Subref table order (each record = a TARGET (objectDictIndex, offsetInObject) referenced via
// 0x00800000|subrefIndex):
// material     (RenderMaterialData, +0x14)
// island area  (RenderModelData, +0x120)
// island aabb  (RenderModelData, +0xA0)
// H x hotpoint (HotPointData, +0x10 + i*0x70)
// S x spline   (SplineData, +0x10 + i*0x20)
// G x grab     (GrabData, +0x20 + i*0x50)
// 3 x physics  (AssemblyDefinition, +0x70),(+0x40),(+0xB0) = PartDef LTM/inertia/material
// instance     (InstanceData, +0x20)
//
public static class DmoWiringBuilder
{
    // Fixed dict indices in the stock 25-object DMO order.
    public const uint DictRenderMaterialData = 1;
    public const uint DictDmoData = 2;
    public const uint DictInstanceData = 3;
    public const uint DictRenderModelData = 11;
    public const uint DictHotPointData = 13;
    public const uint DictSplineData = 14;
    public const uint DictGrabData = 15;
    public const uint DictAssemblyDefinition = 21;

    // Element strides / first-element offsets within each gameplay object.
    private const uint HotPointFirst = 0x10, HotPointStride = 0x70;   // tHotPoint = 112 B
    private const uint SplineFirst = 0x10, SplineStride = 0x20;
    private const uint GrabFirst = 0x20, GrabStride = 0x50;           // tGrab = 80 B

    // 0x00800000 | subrefIndex: encoding an object slot uses to reference subref N.
    public static uint SubrefRef(int subrefIndex) => 0x00800000u | (uint)subrefIndex;

    //
    // Build the ordered subref table for a DMO with H hotpoints, S grind splines, G grabs.
    // Returns the records plus the well-known indices callers need to wire the referencing objects
    // (EmbeddedData tables, Assembly slots, OptiMesh slots, TOC instance entry).
    //
    public static DmoSubrefLayout BuildSubrefs(int numHotpoints, int numSplines, int numGrabs,
        uint assemblyDefinitionDictIndex = DictAssemblyDefinition)
    {
        var r = new List<ArenaSubrefRecord>();

        int material = r.Count; r.Add(new(DictRenderMaterialData, 0x14));
        int islandArea = r.Count; r.Add(new(DictRenderModelData, 0x120));
        int islandAabb = r.Count; r.Add(new(DictRenderModelData, 0xA0));

        int hotpointBase = r.Count;
        for (int i = 0; i < numHotpoints; i++)
            r.Add(new(DictHotPointData, HotPointFirst + (uint)i * HotPointStride));

        int splineBase = r.Count;
        for (int i = 0; i < numSplines; i++)
            r.Add(new(DictSplineData, SplineFirst + (uint)i * SplineStride));

        int grabBase = r.Count;
        for (int i = 0; i < numGrabs; i++)
            r.Add(new(DictGrabData, GrabFirst + (uint)i * GrabStride));

        // Physics: the runtime Assembly's part points at its definition's LTM/inertia/material.
        // Order fixed as in stock: +0x70 (inverseBodyLTM), +0x40 (inertia), +0xB0 (material).
        // Bare (no-gameplay) DMOs (the stock "cardboard box" cube) drop the EmbeddedData/HotPoint/
        // Spline/Grab objects, so every object after RenderModelData shifts down by 4; the
        // AssemblyDefinition the physics subrefs target is then at dict 17 not 21.
        int physicsBase = r.Count;
        r.Add(new(assemblyDefinitionDictIndex, 0x70));
        r.Add(new(assemblyDefinitionDictIndex, 0x40));
        r.Add(new(assemblyDefinitionDictIndex, 0xB0));

        int instance = r.Count; r.Add(new(DictInstanceData, 0x20));

        return new DmoSubrefLayout(r, material, islandArea, islandAabb,
            hotpointBase, splineBase, grabBase, physicsBase, instance);
    }

    // 25-type DMO TOC type map (fixed canonical list; only material subref/data carry real
    // start indices, the rest map to the entry count = 5).
    private static readonly uint[] TypeMapOrder =
    {
        0x00EB0066, 0x00EB0005, 0x00EB0067, 0x00EB0006, 0x00EB0001, 0x00EB000A,
        0x00EB0065, 0x00EB0007, 0x00EB0069, 0x00EB000D, 0x00EB006B, 0x00EB0019,
        0x00EB0064, 0x00EB0004, 0x00EB0068, 0x00EB0009, 0x00EB0016, 0x00EB0013,
        0x00EB0014, 0x00EB0018, 0x00EB0017, 0x00EB0020, 0x00EB0024, 0x00EB0026,
        0x00EB0027,
    };

    private const uint RwRenderMaterialSubref = 0x00EB0066;
    private const uint RwRenderMaterialData = 0x00EB0005;
    private const uint RwInstanceSubref = 0x00EB0069;
    private const uint RwInstanceData = 0x00EB000D;
    private const uint RwDmoData = 0x00EB001D;

    //
    // Build the 5-entry DMO TOC + 25-type map. GUIDs are content-derived (material-name / instance /
    // dmo GUIDs), supplied by the caller; entry types, object pointers and type map are the fixed DMO
    // structure. instanceSubrefIndex is the last subref (the instance).
    //
    public static ArenaTocSpec BuildToc(
        ulong materialSubrefGuid,
        ulong materialDataGuid,
        ulong instanceSubrefGuid,
        ulong instanceDataGuid,
        ulong dmoDataGuid,
        int instanceSubrefIndex)
    {
        var entries = new List<ArenaTocEntry>
        {
            new(0, materialSubrefGuid, RwRenderMaterialSubref, SubrefRef(0)),           // subref[0] material
            new(0, materialDataGuid,   RwRenderMaterialData,   DictRenderMaterialData), // dict[1]
            new(0, instanceSubrefGuid, RwInstanceSubref,       SubrefRef(instanceSubrefIndex)),
            new(0, instanceDataGuid,   RwInstanceData,         DictInstanceData),        // dict[3]
            new(0, dmoDataGuid,        RwDmoData,              DictDmoData),             // dict[2]
        };

        int count = entries.Count; // 5
        var typeMap = new (uint TypeId, uint StartIndex)[TypeMapOrder.Length];
        for (int i = 0; i < TypeMapOrder.Length; i++)
        {
            uint start = TypeMapOrder[i] switch
            {
                RwRenderMaterialSubref => 0u,
                RwRenderMaterialData => 1u,
                _ => (uint)count,
            };
            typeMap[i] = (TypeMapOrder[i], start);
        }

        return new ArenaTocSpec { Entries = entries, TypeMap = typeMap };
    }
}

// Result of BuildSubrefs: records + the base indices callers use to wire referencing
// objects (EmbeddedData atom tables, Assembly part slots, OptiMesh material/island slots, TOC
// instance entry).
public sealed record DmoSubrefLayout(
    IReadOnlyList<ArenaSubrefRecord> Records,
    int MaterialIndex,
    int IslandAreaIndex,
    int IslandAabbIndex,
    int HotpointBase,
    int SplineBase,
    int GrabBase,
    int PhysicsBase,
    int InstanceIndex);
