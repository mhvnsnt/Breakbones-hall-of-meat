using Arena.Build;
using Arena.Collision;
using Arena.Pegasus.Mesh;
using Arena.Format;
using Arena.Platforms.Xbox.Rx2;
using Arena.Mesh;

namespace Arena.Tests;

/// <summary>
/// Validates the full GLB→DMO orchestrator (DmoModelBuilder): it assembles a structurally-valid
/// 25-object DMO arena (stock object order) that writes + reparses, and yields an asset GUID.
/// </summary>
public sealed class CubeDmoModelTests
{
    [Fact]
    public void DmoModel_Cube_Assembles25Objects_InStockOrder_AndReparses()
    {
        var mesh = new MinMesh();
        var collision = DmoPrimitives.Cube(System.Numerics.Vector3.Zero, new System.Numerics.Vector3(0.5f));

        var result = DmoModelBuilder.Build(mesh, collision, "cube");
        Assert.NotEqual(0ul, result.AssetGuid);

        using var ms = new MemoryStream();
        DmoRX2Composer.Write(result.Spec, ms, "cube_dmo");
        byte[] rx2 = ms.ToArray();

        var parsed = ArenaBinary.Parse(rx2);
        Assert.Equal(25, parsed.Objects.Count);
        for (int i = 0; i < 25; i++)
            Assert.Equal(DmoRX2Composer.StockObjectOrder[i], parsed.Objects[i].TypeId);
    }

    /// <summary>
    /// Regression: every TableOfContents entry must have a UNIQUE m_uiGuid. On arena load the engine
    /// inserts each TOC-exported object into a guid-keyed global registry that REJECTS duplicates
    /// (recomp sub_8286B7C0). If two TOC entries share a guid, the second object (e.g. InstanceData)
    /// never registers and the DMO is never enumerated as a droppable model. The old builder reused
    /// the *Subref guid for the paired *Data entry, colliding TOC[0]==TOC[1] and TOC[2]==TOC[3].
    /// </summary>
    [Fact]
    public void DmoModel_Cube_TocEntryGuids_AreAllDistinct()
    {
        var mesh = new MinMesh();
        var collision = DmoPrimitives.Cube(System.Numerics.Vector3.Zero, new System.Numerics.Vector3(0.5f));

        var result = DmoModelBuilder.Build(mesh, collision, "cube");
        using var ms = new MemoryStream();
        DmoRX2Composer.Write(result.Spec, ms, "cube_dmo");
        byte[] rx2 = ms.ToArray();

        var parsed = ArenaBinary.Parse(rx2);
        var toc = parsed.Objects.Single(o => o.TypeId == Arena.Platforms.Common.RwTypeIds.TableOfContents);

        // TOC layout (DynamicTocBuilder): header 0x14, then 5 entries of 0x18; m_uiGuid at entry+0x08 (u64 BE).
        const int TocHeaderSize = 0x14, TocEntrySize = 0x18;
        int count = System.Buffers.Binary.BinaryPrimitives.ReadUInt32BigEndian(rx2.AsSpan(toc.Ptr, 4)) is var c ? (int)c : 0;
        Assert.Equal(5, count);

        var guids = new List<ulong>();
        for (int i = 0; i < count; i++)
        {
            int off = toc.Ptr + TocHeaderSize + i * TocEntrySize + 8;
            guids.Add(System.Buffers.Binary.BinaryPrimitives.ReadUInt64BigEndian(rx2.AsSpan(off, 8)));
        }

        Assert.Equal(count, guids.Distinct().Count()); // all 5 TOC guids must be unique
    }

    /// <summary>
    /// The DMO must ship the COMPACT stock-DMO vertex descriptor (stride 20: FLOAT16_4 position @0,
    /// FLOAT16_2 UV @8, DEC3N_V binormal @12, DEC3N_V tangent @16) — matching the stock cardboard-box
    /// cube DMO — NOT the stride-36 static-mesh layout. A wrong stride leaves the IB base-resource page
    /// unbound → memcpy AV to guest 0x20000 during dropper instantiation.
    /// </summary>
    [Fact]
    public void DmoModel_Cube_VertexDescriptor_IsCompactStride20()
    {
        var mesh = new MinMesh();
        var collision = DmoPrimitives.Cube(System.Numerics.Vector3.Zero, new System.Numerics.Vector3(0.5f));

        var result = DmoModelBuilder.Build(mesh, collision, "cube");
        using var ms = new MemoryStream();
        DmoRX2Composer.Write(result.Spec, ms, "cube_dmo");
        byte[] rx2 = ms.ToArray();

        var parsed = ArenaBinary.Parse(rx2);
        var vd = parsed.Objects.Single(o => o.TypeId == 0x000200E9u); // VertexDescriptor
        var s = rx2.AsSpan(vd.Ptr);

        ushort numElements = System.Buffers.Binary.BinaryPrimitives.ReadUInt16BigEndian(s.Slice(0x08, 2));
        Assert.Equal(4, numElements);

        // Element 0: FLOAT16_4 position, usage POSITION(0), type 1, offset 0.
        int e0 = 0x10;
        Assert.Equal(0, System.Buffers.Binary.BinaryPrimitives.ReadUInt16BigEndian(s.Slice(e0 + 0x02, 2)));           // offset
        Assert.Equal(0x001A2360u, System.Buffers.Binary.BinaryPrimitives.ReadUInt32BigEndian(s.Slice(e0 + 0x04, 4))); // FLOAT16_4
        Assert.Equal(0, s[e0 + 0x09]); // usage POSITION
        Assert.Equal(1, s[e0 + 0x0B]); // type

        // Stride byte (after 4 elements) == 20.
        int strideOff = 0x10 + numElements * 16;
        Assert.Equal(20, s[strideOff]);
    }

    /// <summary>Minimal single-part mesh input (one triangle) — enough to exercise the graphics assembly.</summary>
    private sealed class MinMesh : IMeshPsgInput
    {
        public (float X, float Y, float Z) BoundsMin => (-0.5f, -0.5f, -0.5f);
        public (float X, float Y, float Z) BoundsMax => (0.5f, 0.5f, 0.5f);
        public IReadOnlyList<MeshPart> Parts { get; } = new[]
        {
            new MeshPart(new byte[3 * MeshVertexPacker.Stride], new byte[3 * 2], 0),
        };
        public string MaterialName => "cube_mat";
        public RenderMaterialDataBuilder.MaterialTextureOverrides? TextureChannelOverrides => null;
    }
}
