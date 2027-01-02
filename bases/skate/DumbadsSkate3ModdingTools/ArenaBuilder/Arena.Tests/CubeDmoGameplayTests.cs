using System.Buffers.Binary;
using System.Numerics;
using Arena.Collision;
using Arena.Platforms.Xbox.Rx2;

namespace Arena.Tests;

/// <summary>
/// Validates that the cube's gameplay objects (grinds, grabs) and their EmbeddedData atom tables are
/// count-consistent with the subref wiring — i.e. every grab/spline the objects contain has exactly one
/// matching subref and one matching EmbeddedData atom pointing at it.
/// </summary>
public sealed class CubeDmoGameplayTests
{
    [Fact]
    public void CubeGameplay_CountsAndAtoms_ConsistentWithWiring()
    {
        // Cube: 4 top-edge grinds + 4 top-edge grabs, no hotpoints.
        var layout = DmoWiringBuilder.BuildSubrefs(numHotpoints: 0, numSplines: 4, numGrabs: 4);
        var g = CubeDmoGameplayBuilder.Build(
            center: Vector3.Zero, halfExtents: new Vector3(0.5f), layout, arenaId: 0x2c70170700f1a6d7ul);

        Assert.Equal(0, g.NumHotpoints);
        Assert.Equal(4, g.NumSplines);
        Assert.Equal(4, g.NumGrabs);

        // Subref layout matches: material,island,island, spline0-3, grab0-3, physics×3, instance = 15.
        Assert.Equal(15, layout.Records.Count);
        Assert.Equal(3, layout.SplineBase);
        Assert.Equal(7, layout.GrabBase);
        Assert.Equal(11, layout.PhysicsBase);
        Assert.Equal(14, layout.InstanceIndex);

        // GrabData header: m_uiNumGrabs at +0.
        uint grabCount = BinaryPrimitives.ReadUInt32BigEndian(g.GrabData.AsSpan(0, 4));
        Assert.Equal(4u, grabCount);

        // EmbeddedData: counts + atoms point at the exact subref indices.
        var e = g.EmbeddedData;
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(e.AsSpan(o, 4));
        Assert.Equal(0u, U(0x04));  // hotpoints
        Assert.Equal(4u, U(0x08));  // grinds
        Assert.Equal(4u, U(0x0C));  // grabs
        uint gsOff = U(0x18);       // m_pGrindSplines
        uint grOff = U(0x1C);       // m_pGrabSplines
        for (int i = 0; i < 4; i++)
        {
            Assert.Equal(0x00800000u | (uint)(layout.SplineBase + i), U((int)gsOff + i * 8 + 4));
            Assert.Equal(0x00800000u | (uint)(layout.GrabBase + i), U((int)grOff + i * 8 + 4));
        }
    }
}
