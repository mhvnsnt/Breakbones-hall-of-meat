using System.Buffers.Binary;
using System.Numerics;
using Arena.Build;
using Arena.Platforms.Common;

namespace Arena.Tests;

/// <summary>
/// Byte-diffs the DMO collision-aggregate builders (the Volume wrapper + the aggregate MappedArray that
/// groups ClusteredMesh + the box proxy) against a stock DMO. These are structural (not geometry-
/// dependent) so they must match; the ClusteredMesh / box-decomposition content does not and is not
/// compared here.
/// </summary>
public sealed class DmoCollisionAggregateTests
{
    private static byte[] Obj(byte[] d, int dictIndex)
    {
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(d.AsSpan(o, 4));
        int ds = (int)U(0x30), o = ds + dictIndex * 24;
        return d.AsSpan((int)U(o), (int)U(o + 8)).ToArray();
    }

    [Fact]
    public void AggregateVolume_And_MappedArrayA_MatchStock()
    {
        string path = Path.Combine(AppContext.BaseDirectory, "TestData", "dmo",
            "dmo_barriers__0x2c701707000f00df.rx2");
        byte[] d = File.ReadAllBytes(path);

        byte[] stockVolume = Obj(d, 17);     // aggregate Volume → MappedArray-A(18)
        byte[] stockMappedA = Obj(d, 18);    // aggregate of [ClusteredMesh(19), MappedArray-B(20)]

        byte[] genVolume = DmoModelBuilder.BuildAggregateVolume(18);
        byte[] genMappedA = DmoModelBuilder.BuildAggregateMappedArray(
            new uint[] { 19, 20 }, Vector3.Zero, Vector3.Zero);

        Assert.Equal(stockVolume, genVolume);
        Assert.Equal(stockMappedA, genMappedA);
    }
}
