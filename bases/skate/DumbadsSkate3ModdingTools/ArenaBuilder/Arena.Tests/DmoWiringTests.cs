using System.Buffers.Binary;
using Arena.Platforms.Common;
using Arena.Platforms.Xbox.Rx2;
using Arena.Format;

namespace Arena.Tests;

/// <summary>
/// Proves the deterministic DMO wiring generator (subref table + TOC) reproduces stock exactly.
/// The subref table is pure structure (dict-index + offset, no GUIDs) so it is diffed byte-exact;
/// the TOC entry types / object-pointers / type-map are diffed structurally and, when fed the stock
/// content GUIDs, byte-exact too.
/// </summary>
public sealed class DmoWiringTests
{
    private static byte[] StockBarriers()
    {
        string path = Path.Combine(AppContext.BaseDirectory, "TestData", "dmo",
            "dmo_barriers__0x2c701707000f00df.rx2");
        return File.ReadAllBytes(path);
    }

    [Fact]
    public void Subrefs_MatchStock_ForBarriersCounts()
    {
        byte[] d = StockBarriers();
        var stock = ExtractSubrefs(d);

        // Barriers has 4 hotpoints, 2 splines, 6 grabs (derived from the stock table).
        var gen = DmoWiringBuilder.BuildSubrefs(numHotpoints: 4, numSplines: 2, numGrabs: 6);

        Assert.Equal(stock.Count, gen.Records.Count);
        for (int i = 0; i < stock.Count; i++)
        {
            Assert.Equal(stock[i].ObjectDictIndex, gen.Records[i].ObjectDictIndex);
            Assert.Equal(stock[i].OffsetInObject, gen.Records[i].OffsetInObject);
        }
        // Instance subref is last; EmbeddedData atoms start at the hotpoint base.
        Assert.Equal(stock.Count - 1, gen.InstanceIndex);
        Assert.Equal(3, gen.HotpointBase);
    }

    [Fact]
    public void Toc_MatchesStock_ByteExact_WithStockGuids()
    {
        byte[] d = StockBarriers();
        (byte[] tocBytes, ulong[] guids) = ExtractToc(d);
        var stockSubrefs = ExtractSubrefs(d);

        var tocSpec = DmoWiringBuilder.BuildToc(
            materialSubrefGuid: guids[0],
            materialDataGuid: guids[1],
            instanceSubrefGuid: guids[2],
            instanceDataGuid: guids[3],
            dmoDataGuid: guids[4],
            instanceSubrefIndex: stockSubrefs.Count - 1);

        byte[] gen = DynamicTocBuilder.Build(tocSpec);
        Assert.Equal(tocBytes.Length, gen.Length);
        Assert.Equal(tocBytes, gen);
    }

    // ── stock extract helpers ────────────────────────────────────────────────

    private static List<ArenaSubrefRecord> ExtractSubrefs(byte[] d)
    {
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(d.AsSpan(o, 4));
        int sectionsStart = (int)U(0x34);
        int typesSec = sectionsStart + 0x1C;
        int regCount = (int)U(typesSec + 4);
        int guidSec = typesSec + 0x0C + regCount * 4;
        int subrefSec = guidSec + 0x24;
        int count = (int)U(subrefSec + 4);
        int recordsOff = (int)U(subrefSec + 0x14);
        var recs = new List<ArenaSubrefRecord>(count);
        for (int i = 0; i < count; i++)
            recs.Add(new ArenaSubrefRecord(U(recordsOff + i * 8), U(recordsOff + i * 8 + 4)));
        return recs;
    }

    private static (byte[] Toc, ulong[] Guids) ExtractToc(byte[] d)
    {
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(d.AsSpan(o, 4));
        ulong U64(int o) => BinaryPrimitives.ReadUInt64BigEndian(d.AsSpan(o, 8));
        int num = (int)U(0x20), ds = (int)U(0x30);
        int tocPtr = -1, tocSize = 0;
        for (int i = 0; i < num; i++)
        {
            int o = ds + i * 24;
            if (U(o + 0x14) == RwTypeIds.TableOfContents) { tocPtr = (int)U(o); tocSize = (int)U(o + 8); break; }
        }
        var toc = d.AsSpan(tocPtr, tocSize).ToArray();
        int arr = tocPtr + (int)U(tocPtr + 4);
        var guids = new ulong[5];
        for (int i = 0; i < 5; i++) guids[i] = U64(arr + i * 0x18 + 8);
        return (toc, guids);
    }
}
