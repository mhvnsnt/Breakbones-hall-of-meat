using System.Buffers.Binary;
using Arena.Platforms.Common;
using Arena.Pegasus.Collision;

namespace Arena.Tests;

/// <summary>
/// Validates the populated EmbeddedData aggregate (the DMO's hotpoint/grind/grab atom tables)
/// reproduces stock byte-for-byte, given the subref indices the wiring generator assigns.
/// </summary>
public sealed class EmbeddedDataAtomTests
{
    [Fact]
    public void EmbeddedData_Populated_MatchesStock()
    {
        string path = Path.Combine(AppContext.BaseDirectory, "TestData", "dmo",
            "dmo_barriers__0x2c701707000f00df.rx2");
        byte[] d = File.ReadAllBytes(path);
        byte[] stock = ExtractObject(d, RwTypeIds.EmbeddedData);

        // Barriers: 4 hotpoints (subref 3-6), 2 grinds (7-8), 6 grabs (9-14) — the exact indices
        // DmoWiringBuilder assigns for (H=4,S=2,G=6).
        byte[] gen = EmbeddedDataBuilder.Build(
            hotpointSubrefs: new[] { 3, 4, 5, 6 },
            grindSplineSubrefs: new[] { 7, 8 },
            grabSplineSubrefs: new[] { 9, 10, 11, 12, 13, 14 });

        Assert.Equal(stock.Length, gen.Length);
        Assert.Equal(stock, gen);
    }

    private static byte[] ExtractObject(byte[] d, uint typeId)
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
