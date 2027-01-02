using System.Buffers.Binary;
using Arena.Build;
using Arena.Platforms.Common;
using Arena.Format;

namespace Arena.Tests;

/// <summary>
/// End-to-end: builds a flat plane world with a DMO cube on it, then validates both artifacts parse
/// and the world sim census references the cube's asset GUID.
/// </summary>
public sealed class DmoWorldBuildTests
{
    [Fact]
    public void BuildFlatWorldWithCube_ProducesParseableCube_And_WorldCensus()
    {
        string dir = Path.Combine(Path.GetTempPath(), "dmo_flatworld_" + Guid.NewGuid().ToString("N"));
        try
        {
            var outp = DmoWorldBuilder.BuildFlatWorldWithCube(dir);

            Assert.True(File.Exists(outp.CubeRx2Path));
            Assert.True(File.Exists(outp.WorldRx2Path));
            Assert.NotEqual(0ul, outp.CubeAssetGuid);

            // Cube DMO: 25 objects, stock order.
            var cube = ArenaBinary.Parse(File.ReadAllBytes(outp.CubeRx2Path));
            Assert.Equal(25, cube.Objects.Count);
            Assert.Contains(cube.Objects, o => o.TypeId == RwTypeIds.DmoData);
            Assert.Contains(cube.Objects, o => o.TypeId == 0x00080006u);   // ClusteredMesh
            Assert.Contains(cube.Objects, o => o.TypeId == RwTypeIds.GrabData);
            Assert.Contains(cube.Objects, o => o.TypeId == 0x00040006u);   // Assembly (physics)

            // World sim: ground collision + a census placing the cube by GUID.
            byte[] w = File.ReadAllBytes(outp.WorldRx2Path);
            var world = ArenaBinary.Parse(w);
            Assert.Contains(world.Objects, o => o.TypeId == 0x00080006u);  // ground ClusteredMesh
            var dmoObj = world.Objects.First(o => o.TypeId == RwTypeIds.DmoData);
            uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(w.AsSpan(o, 4));
            ulong U64(int o) => BinaryPrimitives.ReadUInt64BigEndian(w.AsSpan(o, 8));
            Assert.Equal(1u, U(dmoObj.Ptr + 0x04));                        // 1 placed DMO
            uint tdmo = U(dmoObj.Ptr + 0x0C);                             // m_DMOs offset
            Assert.Equal(outp.CubeAssetGuid, U64(dmoObj.Ptr + (int)tdmo + 0x70)); // m_uiGuidInstance = cube GUID
        }
        finally
        {
            try { Directory.Delete(dir, true); } catch { }
        }
    }
}
