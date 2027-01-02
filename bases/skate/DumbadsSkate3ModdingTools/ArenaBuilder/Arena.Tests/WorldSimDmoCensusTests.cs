using System.Buffers.Binary;
using System.Numerics;
using Arena.Collision;
using Arena.Platforms.Common;
using Arena.Format;

namespace Arena.Tests;

/// <summary>
/// Validates the world-sim DMO placement census: a ground-plane collision arena whose DMOData object
/// lists a cube placement by asset GUID + transform, exactly the shape SpawnStatic reads.
/// </summary>
public sealed class WorldSimDmoCensusTests
{
    private const ulong CubeAssetGuid = 0x2C701707000F00DFUL;

    [Fact]
    public void WorldSim_PlacesCube_CensusHasGuidAndTransform()
    {
        var ground = DmoPrimitives.GroundPlane(halfSize: 50f);
        var placement = new WorldSimDmoComposer.Placement(
            AssetGuid: CubeAssetGuid,
            Transform: Translation(0f, 1f, 0f),          // cube 1m above the plane
            BBoxMin: new Vector3(-0.5f, 0.5f, -0.5f),
            BBoxMax: new Vector3(0.5f, 1.5f, 0.5f),
            Name: "cube_dmo");

        ArenaSpec? spec = WorldSimDmoComposer.Compose(ground, new[] { placement });
        Assert.NotNull(spec);

        // DMOData object must carry the census.
        var dmo = spec!.Objects.Single(o => o.TypeId == RwTypeIds.DmoData);
        byte[] b = dmo.Data;
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(b.AsSpan(o, 4));
        ulong U64(int o) => BinaryPrimitives.ReadUInt64BigEndian(b.AsSpan(o, 8));

        Assert.Equal(1u, U(0x04));                        // m_uiNumDMOs
        uint dmosOff = U(0x0C);                            // m_DMOs rel offset → tDMO array
        int tdmo = (int)dmosOff;
        // tDMO: transform(64) + AABB(32) + m_uiGuid(8) + m_uiGuidLocal(8) + m_uiGuidInstance(8) + ...
        Assert.Equal(CubeAssetGuid, U64(tdmo + 0x70));    // m_uiGuidInstance = the placed cube's GUID
        // translation row (row 3 of the affine matrix) = (0,1,0)
        float ty = BitConverter.Int32BitsToSingle((int)U(tdmo + 0x30 + 4)); // row3.y at matrix+0x34
        Assert.Equal(1f, ty, 3);

        // Whole arena must write + reparse cleanly for X360.
        using var ms = new MemoryStream();
        GeneralArenaBuilder.Write(spec, ms, ArenaPlatform.Xbox360, "worldsim_test");
        byte[] arena = ms.ToArray();
        var parsed = ArenaBinary.Parse(arena);
        Assert.Contains(parsed.Objects, o => o.TypeId == RwTypeIds.DmoData);
        Assert.Contains(parsed.Objects, o => o.TypeId == 0x00080006u); // ClusteredMesh (ground)
    }

    private static Matrix4x4 Translation(float x, float y, float z)
    {
        // Row-major identity with translation in row 3 (matches tDMO m_TransformMatrix layout).
        var m = Matrix4x4.Identity;
        m.M41 = x; m.M42 = y; m.M43 = z;
        return m;
    }
}
