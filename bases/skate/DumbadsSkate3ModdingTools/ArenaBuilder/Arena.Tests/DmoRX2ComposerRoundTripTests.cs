using System.Buffers.Binary;
using System.Text;
using Arena.Format;
using Arena.Platforms.Xbox.Rx2;

namespace Arena.Tests;

/// <summary>
/// Rigorous audit of <see cref="DmoRX2Composer"/> against stock Skate 3 DMO .rx2 files.
///
/// The definitive check is a round-trip: parse a stock DMO's arena, extract every object + subref +
/// the type registry exactly as they sit on disk, feed them back through the composer +
/// <see cref="GeneralArenaBuilder"/>, and assert the rebuilt bytes equal the original. If the arena
/// framing (header, section manifest, dictionary, subref tables, base-resource split, alignment) is
/// wrong in any byte, this fails and points at the offset.
///
/// The one intentionally non-deterministic field is the arena ID (allocator-derived from the output
/// label); it is normalized to the stock value at its three known slots before diffing.
/// </summary>
public sealed class DmoRX2ComposerRoundTripTests
{
    private const int X360HeaderSize = 0xAC;
    private const int DictEntrySize = 24;

    private static string DmoDir => Path.Combine(AppContext.BaseDirectory, "TestData", "dmo");

    public static IEnumerable<object[]> StockDmos()
    {
        if (!Directory.Exists(DmoDir)) yield break;
        foreach (var f in Directory.GetFiles(DmoDir, "*.rx2").OrderBy(x => x))
            yield return new object[] { Path.GetFileName(f) };
    }

    [Theory]
    [MemberData(nameof(StockDmos))]
    public void RoundTrip_ExtractedObjects_RebuildByteIdentical(string fileName)
    {
        byte[] stock = File.ReadAllBytes(Path.Combine(DmoDir, fileName));
        Parsed p = Extract(stock);

        ArenaUniqueIdAllocator.Reset();
        var spec = DmoRX2Composer.Compose(p.ArenaId, p.Objects, p.Registry, EmptyToc, p.Subrefs);
        using var ms = new MemoryStream();
        DmoRX2Composer.Write(spec, ms, fileName);
        byte[] rebuilt = ms.ToArray();

        NormalizeArenaId(rebuilt, p.ArenaId, p.Registry.Length);

        File.WriteAllBytes(Path.Combine(DmoDir, fileName + ".rebuilt"), rebuilt);

        int diff = FirstDiff(stock, rebuilt);
        bool ok = diff < 0 && stock.Length == rebuilt.Length;
        Assert.True(ok,
            $"{fileName}: stockLen=0x{stock.Length:X} rebuiltLen=0x{rebuilt.Length:X} " +
            $"firstDiff=0x{diff:X} ({(diff < 0 ? "n/a" : Region(p, diff))})\n" +
            (diff < 0 ? "" : Hexdiff(stock, rebuilt, diff)));
    }

    /// <summary>The physics builders were templated from dmo_barriers/0x2c701707000f00df; assert they
    /// reproduce that exact object's stock bytes (identity check for the template + patch path).</summary>
    [Fact]
    public void PhysicsBuilders_ReproduceStock_ForTemplateSourceDmo()
    {
        string path = Path.Combine(DmoDir, "dmo_barriers__0x2c701707000f00df.rx2");
        if (!File.Exists(path)) return; // data not present
        byte[] stock = File.ReadAllBytes(path);
        Parsed p = Extract(stock);

        byte[] stockAssemblyDef = ObjectAt(p, 0x00040007);
        byte[] stockBitTable    = ObjectAt(p, 0x0001000F);
        byte[] stockAssembly    = ObjectAt(p, 0x00040006);

        // Stock dict indices for this DMO: box Volume = 0x11, BitTable = 0x16, AssemblyDefinition = 0x15.
        byte[] genAssemblyDef = Arena.Pegasus.Collision.AssemblyDefinitionBuilder
            .Build(volumeDictIndex: 0x11, cullingTableDictIndex: 0x16);
        byte[] genBitTable = Arena.Pegasus.Collision.BitTableBuilder.Build(1);
        byte[] genAssembly = Arena.Pegasus.Collision.AssemblyBuilder
            // Stock barrier DMO had 24 subrefs → physics at 15/16/17 (0x0F base); reproduce exactly.
            .Build(definitionDictIndex: 0x15, cullingTableDictIndex: 0x16, physicsSubrefBase: 15);

        Assert.Equal(stockAssemblyDef, genAssemblyDef);
        Assert.Equal(stockBitTable, genBitTable);
        Assert.Equal(stockAssembly, genAssembly);
    }

    // ── stock DMO arena parse ────────────────────────────────────────────────

    private sealed record Parsed(
        uint ArenaId, int MainBase, uint[] Registry,
        IReadOnlyList<ArenaObjectSpec> Objects, ArenaSubrefSpec? Subrefs,
        int DictStart, int SubrefRecordsOff, int SubrefDictOff, IReadOnlyList<(int Ptr, int Size, uint TypeId, int DataOff)> Dict);

    private static Parsed Extract(byte[] d)
    {
        uint U(int o) => BinaryPrimitives.ReadUInt32BigEndian(d.AsSpan(o, 4));
        uint arenaId = U(0x1C);
        int num = (int)U(0x20);
        int dictStart = (int)U(0x30);
        int sectionsStart = (int)U(0x34);      // = 0xAC on X360
        int mainBase = (int)U(0x44);

        // Type registry: SectionTypes (0x00010005) sits at sectionsStart + 0x1C.
        int typesSec = sectionsStart + 0x1C;
        int regCount = (int)U(typesSec + 4);
        var registry = new uint[regCount];
        for (int i = 0; i < regCount; i++) registry[i] = U(typesSec + 0x0C + i * 4);

        // Subref section 0x00010007 at sectionsStart + 0x1C + 0x0C + N*4 + 0x24.
        int guidSec = typesSec + 0x0C + regCount * 4;
        int subrefSec = guidSec + 0x24;
        int subrefCount = (int)U(subrefSec + 4);
        int subrefRecordsOff = (int)U(subrefSec + 0x14);
        int subrefDictOff = (int)U(subrefSec + 0x10);
        var recs = new List<ArenaSubrefRecord>(subrefCount);
        for (int i = 0; i < subrefCount; i++)
        {
            uint objIdx = U(subrefRecordsOff + i * 8);
            uint off = U(subrefRecordsOff + i * 8 + 4);
            recs.Add(new ArenaSubrefRecord(objIdx, off));
        }

        // Dictionary → object specs (in dict order). BaseResource data lives at mainBase + ptr.
        var objs = new List<ArenaObjectSpec>(num);
        var dict = new List<(int, int, uint, int)>(num);
        for (int i = 0; i < num; i++)
        {
            int o = dictStart + i * DictEntrySize;
            int ptr = (int)U(o);
            int size = (int)U(o + 8);
            uint tid = U(o + 0x14);
            bool isBase = tid >= 0x00010030 && tid <= 0x0001003F;
            int dataOff = isBase ? mainBase + ptr : ptr;
            var data = d.AsSpan(dataOff, size).ToArray();
            // Stock alignment: render-engine graphics objects (0x0002xxxx: VBuf/IBuf/VDesc/MeshHelper),
            // the physics BitTable (0x0001000F), and the graphics BaseResources pack at 4-byte
            // alignment; pegasus/collision/framework objects use 16.
            bool align4 = (tid >= 0x00020000 && tid <= 0x0002FFFF) || tid == 0x0001000F || isBase;
            uint align = align4 ? 4u : 0x10u;
            objs.Add(new ArenaObjectSpec(data, tid) { Alignment = align });
            dict.Add((ptr, size, tid, dataOff));
        }

        var subrefs = subrefCount > 0 ? new ArenaSubrefSpec(recs) : null;
        return new Parsed(arenaId, mainBase, registry, objs, subrefs, dictStart, subrefRecordsOff, subrefDictOff, dict);
    }

    private static byte[] ObjectAt(Parsed p, uint typeId)
    {
        for (int i = 0; i < p.Objects.Count; i++)
            if (p.Objects[i].TypeId == typeId) return p.Objects[i].Data;
        throw new InvalidOperationException($"stock DMO has no object of type 0x{typeId:X8}");
    }

    /// <summary>Overwrite the composed arena-ID (header 0x1C + the two GUID-section slots) with the
    /// stock value so the diff isolates real content differences.</summary>
    private static void NormalizeArenaId(byte[] rebuilt, uint stockArenaId, int regCount)
    {
        BinaryPrimitives.WriteUInt32BigEndian(rebuilt.AsSpan(0x1C, 4), stockArenaId);
        int guidSec = X360HeaderSize + 0x1C + 0x0C + regCount * 4; // sectionsStart + ncGuidOff
        BinaryPrimitives.WriteUInt32BigEndian(rebuilt.AsSpan(guidSec + 0x0C, 4), stockArenaId);
        BinaryPrimitives.WriteUInt32BigEndian(rebuilt.AsSpan(guidSec + 0x14, 4), stockArenaId);
    }

    private static readonly ArenaTocSpec EmptyToc = new() { Entries = Array.Empty<ArenaTocEntry>() };

    private static int FirstDiff(byte[] a, byte[] b)
    {
        int n = Math.Min(a.Length, b.Length);
        for (int i = 0; i < n; i++) if (a[i] != b[i]) return i;
        return a.Length == b.Length ? -1 : n;
    }

    private static string Region(Parsed p, int off)
    {
        if (off < X360HeaderSize) return "header";
        if (off < p.DictStart)
        {
            foreach (var (ptr, size, tid, dataOff) in p.Dict)
                if (off >= dataOff && off < dataOff + size) return $"object tid=0x{tid:X8}";
            return "sections/objects";
        }
        if (off < p.DictStart + p.Objects.Count * DictEntrySize) return "dictionary";
        if (off >= p.MainBase) return "base-resource pool";
        return "subref tables";
    }

    private static string Hexdiff(byte[] a, byte[] b, int at)
    {
        int start = Math.Max(0, at - 8), end = Math.Min(a.Length, at + 24);
        var sb = new StringBuilder();
        sb.Append("stock  : ");
        for (int i = start; i < end; i++) sb.Append(i == at ? $"[{a[i]:X2}]" : $" {a[i]:X2} ");
        sb.Append("\nrebuilt: ");
        for (int i = start; i < end; i++) sb.Append(i == at ? $"[{b[i]:X2}]" : $" {b[i]:X2} ");
        return sb.ToString();
    }
}
