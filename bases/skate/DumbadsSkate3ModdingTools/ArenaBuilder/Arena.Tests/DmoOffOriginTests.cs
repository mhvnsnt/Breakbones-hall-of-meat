using System.Buffers.Binary;
using Arena.Build;
using Arena.Platforms.Common;
using Arena.Format;

namespace Arena.Tests;

/// <summary>
/// Proves a DMO authored far from origin (e.g. 600 ft out) is handled correctly: the model is
/// recentered to its own origin (local bounds ~ ±half), and the world sim census transform re-applies
/// the authored world position so it spawns exactly where it was built.
/// </summary>
public sealed class DmoOffOriginTests
{
    [Fact]
    public void CubeAuthored600ftOut_ModelIsLocal_CensusPlacesItThere()
    {
        string dir = Path.Combine(Path.GetTempPath(), "dmo_offorigin_" + Guid.NewGuid().ToString("N"));
        try
        {
            var far = new System.Numerics.Vector3(600f, 5f, 0f);
            var outp = DmoWorldBuilder.BuildFlatWorldWithCube(dir, cubeCenter: far, cubeHalf: 0.5f);

            // Cube model: DMOData self bbox must be LOCAL (~ ±0.5), not 600.
            byte[] cube = File.ReadAllBytes(outp.CubeRx2Path);
            byte[] dmoData = ObjBytes(cube, RwTypeIds.DmoData);
            float U(byte[] b, int o) => BinaryPrimitives.ReadSingleBigEndian(b.AsSpan(o, 4));
            uint Uu(byte[] b, int o) => BinaryPrimitives.ReadUInt32BigEndian(b.AsSpan(o, 4));
            uint tdmo = Uu(dmoData, 0x0C);                       // m_DMOs offset
            float bboxMaxX = U(dmoData, (int)tdmo + 0x40 + 16);  // tDMO m_BBox max.x
            Assert.True(MathF.Abs(bboxMaxX) < 5f, $"model bbox should be local, got {bboxMaxX}");

            // World census: tDMO transform translation (row 3) must be ~ (600, 5, 0).
            byte[] world = File.ReadAllBytes(outp.WorldRx2Path);
            byte[] wdmo = ObjBytes(world, RwTypeIds.DmoData);
            uint wt = Uu(wdmo, 0x0C);
            float tx = U(wdmo, (int)wt + 0x30);   // m_TransformMatrix row3.x
            float ty = U(wdmo, (int)wt + 0x34);   // row3.y
            Assert.Equal(600f, tx, 1);
            Assert.Equal(5f, ty, 1);
        }
        finally { try { Directory.Delete(dir, true); } catch { } }
    }

    private static byte[] ObjBytes(byte[] d, uint typeId)
    {
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(d.AsSpan(o, 4));
        int num = (int)U(0x20), ds = (int)U(0x30);
        for (int i = 0; i < num; i++)
        {
            int o = ds + i * 24;
            if (U(o + 0x14) == typeId) return d.AsSpan((int)U(o), (int)U(o + 8)).ToArray();
        }
        throw new InvalidOperationException($"no object 0x{typeId:X8}");
    }
}
