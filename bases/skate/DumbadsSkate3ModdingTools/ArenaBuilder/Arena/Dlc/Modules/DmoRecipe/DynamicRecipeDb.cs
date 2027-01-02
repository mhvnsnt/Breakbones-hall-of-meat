using System.Text;

namespace Arena.Dlc.Modules.DmoRecipe;

//
// Byte-exact C# port of recipe_full.py: the Skate 3 park dynamic_db_*.recipe (object-dropper palette
// DB) parser / rebuilder / add-mod. Round-trips byte-identical vs stock parkassets _000 and the
// DLC-variant recipes (creator _015, play _017).
//
// Body/comp/channel scalars are big-endian. Two sections carry per-recipe variants this parser detects
// and reproduces verbatim:
// Names header: after comps it's 4-byte aligned, then [prefix zeros][selfPtr(=own offset)]
// [mid zeros][nStrings]. Zero-run lengths vary (_000 prefix4/mid4, _015 prefix0/mid0,
// _017 prefix4/mid12). Detected by anchoring on the strings blob + finding the selfPtr.
// Index header: an all-zero lead of variable length then {count,version,ncomp,sizes,offsets}
// whose endianness varies (_000 lead0x12 LE, _015 lead0x08 LE, _017 lead0x0c BE). Detected by which
// (lead,endian) yields version==3 and ncomp==comps.Count.
//
// The dropper-entry mechanism proven by two workflows: a custom skate.create object is a loose rx2
// (keyed by arenaId) + a mod entry in a superset dynamic_db recipe shipped at a higher slot. No bank,
// no worlddmo. To add a custom object without dropping installed content, base on the highest installed
// recipe (e.g. play _017) and emit at the next slot.
//
public sealed class DynamicRecipeDb
{
    public sealed class Chan { public string Shader = ""; public ulong Spid; }
    public sealed class Matinst { public ulong MatvarId; public List<Chan> Chans = new(); }
    public sealed class Lod { public byte Idx; public ulong LodId; public ulong ArenaId; public List<List<Matinst>> Groups = new(); }
    public sealed class Mod { public ulong Id; public List<Lod> Lods = new(); }
    public sealed class Comp { public string Name = ""; public List<Mod> Mods = new(); }
    public sealed class IndexRecord { public ulong Id; public string Comp = ""; public string Name = ""; public byte[]? Raw; }

    public uint Version; public string Name = ""; public uint H1, H2, H3;
    public List<Comp> Comps = new();

    // names section variant (zero-run lengths reproduced verbatim)
    public int NamesPrefix; public int NamesMid; public List<string> Strings = new();

    // index section variant
    public byte[] IndexLead = Array.Empty<byte>(); public bool IndexEndianBig; public uint IndexVersion;
    public byte[] IndexPad = Array.Empty<byte>(); public List<IndexRecord> Records = new();

    // big-endian reader
    private sealed class R
    {
        private readonly byte[] _d; public int P;
        public R(byte[] d) => _d = d;
        public byte U8() => _d[P++];
        public uint U32() { uint v = (uint)((_d[P] << 24) | (_d[P + 1] << 16) | (_d[P + 2] << 8) | _d[P + 3]); P += 4; return v; }
        public ulong U64() { ulong v = 0; for (int i = 0; i < 8; i++) v = (v << 8) | _d[P + i]; P += 8; return v; }
        public string S() { int n = (int)U32(); string v = Encoding.Latin1.GetString(_d, P, n); P += n; return v; }
        public int Len => _d.Length; public byte At(int i) => _d[i];
    }

    // writer
    private sealed class W
    {
        public readonly List<byte> B = new();
        public void U8(byte v) => B.Add(v);
        public void U32(uint v) { B.Add((byte)(v >> 24)); B.Add((byte)(v >> 16)); B.Add((byte)(v >> 8)); B.Add((byte)v); }
        public void U32Le(uint v) { B.Add((byte)v); B.Add((byte)(v >> 8)); B.Add((byte)(v >> 16)); B.Add((byte)(v >> 24)); }
        public void U64(ulong v) { for (int i = 7; i >= 0; i--) B.Add((byte)(v >> (i * 8))); }
        public void S(string v) { var e = Encoding.Latin1.GetBytes(v); U32((uint)e.Length); B.AddRange(e); }
        public int Count => B.Count;
    }

    // static big-endian helpers over a raw span
    private static uint BeU32(byte[] d, int o) => (uint)((d[o] << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3]);
    private static uint LeU32(byte[] d, int o) => (uint)(d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (d[o + 3] << 24));

    private static byte[] StdRecord(ulong mid, ushort compIdx, ushort nameIdx)
    {
        var b = new byte[32];
        for (int i = 0; i < 8; i++) b[i] = (byte)(mid >> ((7 - i) * 8));
        for (int i = 8; i < 18; i++) b[i] = 0xff;
        b[18] = (byte)(compIdx >> 8); b[19] = (byte)compIdx;
        for (int i = 20; i < 24; i++) b[i] = 0xff;
        b[24] = (byte)(nameIdx >> 8); b[25] = (byte)nameIdx;
        b[26] = 0xff; b[27] = 0xff;
        return b;
    }

    public static DynamicRecipeDb Parse(byte[] data)
    {
        var r = new R(data); var rec = new DynamicRecipeDb();
        rec.Version = r.U32(); rec.Name = r.S(); rec.H1 = r.U32(); rec.H2 = r.U32(); rec.H3 = r.U32();
        uint nComps = r.U32();
        for (uint c = 0; c < nComps; c++)
        {
            var comp = new Comp { Name = r.S() }; uint nMods = r.U32();
            for (uint m = 0; m < nMods; m++)
            {
                var mod = new Mod { Id = r.U64() }; uint nLod = r.U32();
                for (uint l = 0; l < nLod; l++)
                {
                    var lod = new Lod { Idx = r.U8(), LodId = r.U64(), ArenaId = r.U64() }; uint nG = r.U32();
                    for (uint g = 0; g < nG; g++)
                    {
                        var grp = new List<Matinst>(); uint nMat = r.U32();
                        for (uint mi = 0; mi < nMat; mi++)
                        {
                            var mat = new Matinst { MatvarId = r.U64() }; uint nChan = r.U32();
                            for (uint ch = 0; ch < nChan; ch++) mat.Chans.Add(new Chan { Shader = r.S(), Spid = r.U64() });
                            grp.Add(mat);
                        }
                        lod.Groups.Add(grp);
                    }
                    mod.Lods.Add(lod);
                }
                comp.Mods.Add(mod);
            }
            rec.Comps.Add(comp);
        }

        // names section: 4-byte aligned after comps, variant header
        while (r.P % 4 != 0) r.P++;
        int A = r.P;
        // Anchor on the strings blob (starts with comp0 name + NUL).
        byte[] cn0 = Encoding.Latin1.GetBytes(rec.Comps[0].Name);
        int B = IndexOf(data, cn0, A, requireNulAfter: true);
        if (B < 0) throw new InvalidDataException("names offset table anchor not found");
        // Backward-search the offset table: offs[0]==B and nStrings stored right before the table.
        int nStrings = -1, tbl = -1;
        for (int nn = 1; B - nn * 4 >= A + 4; nn++)
        {
            int ts = B - nn * 4;
            if (BeU32(data, ts) == (uint)B && BeU32(data, ts - 4) == (uint)nn) { nStrings = nn; tbl = ts; break; }
        }
        if (nStrings < 0) throw new InvalidDataException("names offset table not found");
        // selfPtr = the u32 whose value == its own file position; prefix/mid = surrounding zero-run lengths.
        int selfPos = -1;
        for (int q = A; q < tbl - 4; q += 4)
            if (BeU32(data, q) == (uint)q) { selfPos = q; break; }
        if (selfPos < 0) throw new InvalidDataException("names selfPtr not found");
        rec.NamesPrefix = selfPos - A;
        rec.NamesMid = (tbl - 4) - (selfPos + 4);
        r.P = tbl;
        for (int i = 0; i < nStrings; i++) r.U32();            // discard original offsets (recomputed)
        for (int i = 0; i < nStrings; i++)
        {
            int st = r.P; while (r.P < r.Len && r.At(r.P) != 0) r.P++;
            rec.Strings.Add(Encoding.Latin1.GetString(data, st, r.P - st)); r.P++;
        }

        // index section: variable lead length + variable header endianness
        int ixBase = r.P; int ncexp = rec.Comps.Count;
        int idxLead = 0x12; bool endianBig = false; bool found = false;
        for (int L = 0; L < 0x1c && ixBase + L + 12 <= data.Length; L++)
        {
            bool leadZero = true;
            for (int k = 0; k < L; k++) if (data[ixBase + k] != 0) { leadZero = false; break; }
            if (!leadZero) continue;
            foreach (bool big in new[] { false, true })
            {
                uint v = big ? BeU32(data, ixBase + L + 4) : LeU32(data, ixBase + L + 4);
                uint nc = big ? BeU32(data, ixBase + L + 8) : LeU32(data, ixBase + L + 8);
                if (v == 3 && nc == (uint)ncexp) { idxLead = L; endianBig = big; found = true; break; }
            }
            if (found) break;
        }
        rec.IndexEndianBig = endianBig;
        rec.IndexLead = data.Skip(ixBase).Take(idxLead).ToArray();
        int hp = ixBase + idxLead;
        Func<byte[], int, uint> rd = endianBig ? BeU32 : LeU32;
        uint count = rd(data, hp);
        rec.IndexVersion = rd(data, hp + 4);
        uint ncomp = rd(data, hp + 8);
        int p = hp + 12 + (int)ncomp * 4 + (int)ncomp * 4;     // skip sizes[] + offsets[]
        int rb = p; while (rb < data.Length && data[rb] == 0) rb++;
        rec.IndexPad = data.Skip(p).Take(rb - p).ToArray();
        for (uint i = 0; i < count; i++)
        {
            int ro = rb + (int)i * 32; var r32 = data.Skip(ro).Take(32).ToArray();
            ulong mid = 0; for (int k = 0; k < 8; k++) mid = (mid << 8) | r32[k];
            ushort ci = (ushort)((r32[18] << 8) | r32[19]);
            ushort ni = (ushort)((r32[24] << 8) | r32[25]);
            bool std = StdRecord(mid, ci, ni).AsSpan().SequenceEqual(r32);
            rec.Records.Add(new IndexRecord { Id = mid, Comp = rec.Strings[ci], Name = rec.Strings[ni], Raw = std ? null : r32 });
        }
        return rec;
    }

    public byte[] Build()
    {
        var w = new W();
        w.U32(Version); w.S(Name); w.U32(H1); w.U32(H2); w.U32(H3); w.U32((uint)Comps.Count);
        foreach (var comp in Comps)
        {
            w.S(comp.Name); w.U32((uint)comp.Mods.Count);
            foreach (var mod in comp.Mods)
            {
                w.U64(mod.Id); w.U32((uint)mod.Lods.Count);
                foreach (var lod in mod.Lods)
                {
                    w.U8(lod.Idx); w.U64(lod.LodId); w.U64(lod.ArenaId); w.U32((uint)lod.Groups.Count);
                    foreach (var grp in lod.Groups)
                    {
                        w.U32((uint)grp.Count);
                        foreach (var mat in grp)
                        {
                            w.U64(mat.MatvarId); w.U32((uint)mat.Chans.Count);
                            foreach (var ch in mat.Chans) { w.S(ch.Shader); w.U64(ch.Spid); }
                        }
                    }
                }
            }
        }
        // names section: reproduce the parsed variant header, 4-byte aligned.
        while (w.Count % 4 != 0) w.U8(0);
        int n = Strings.Count;
        for (int i = 0; i < NamesPrefix; i++) w.U8(0);                 // prefix zeros before selfPtr (stored constant)
        w.U32((uint)w.Count);                                          // selfPtr = its own file offset
        // 'mid' is not stored data: it's X360 16-byte alignment padding that puts nStrings (and thus the
        // offset table + blob) on a 16-byte boundary. All stock recipes satisfy nStrings%16==0. Must be
        // recomputed for the current layout; reproducing the parsed NamesMid verbatim misaligns nStrings by
        // the amount the comps section grew when the cube was added (park-load RegArena dangling-ptr crash).
        int namesMid = (16 - (w.Count % 16)) % 16;
        for (int i = 0; i < namesMid; i++) w.U8(0);                    // pad so nStrings lands 16-aligned
        w.U32((uint)n);                                               // nStrings (now 16-aligned)
        int blobStart = w.Count + n * 4;
        var offs = new List<uint>(); int pos = blobStart;
        foreach (var s in Strings) { offs.Add((uint)pos); pos += Encoding.Latin1.GetByteCount(s) + 1; }
        foreach (var o in offs) w.U32(o);
        foreach (var s in Strings) { w.B.AddRange(Encoding.Latin1.GetBytes(s)); w.B.Add(0); }

        // index section: endian-aware header, records comp-major descending by id.
        var nidx = new Dictionary<string, int>();
        for (int i = 0; i < Strings.Count; i++) nidx[Strings[i]] = i;   // keep LAST occurrence
        var compOrder = Comps.Select(c => c.Name).ToList();
        var byComp = compOrder.ToDictionary(c => c, _ => new List<IndexRecord>());
        foreach (var rr in Records) byComp[rr.Comp].Add(rr);
        // 'lead' is not stored data: it's X360 16-byte alignment padding that puts the index header (and
        // therefore the 32-byte records + trailer) on a 16-byte boundary. All stock recipes satisfy
        // idxHdr%16==0 and trailer%16==0. Recompute for the current layout; the parsed IndexLead length is
        // only valid for the original (pre-cube-add) file. (IndexPad below, the record-base pad, is kept.)
        int idxLead = (16 - (w.Count % 16)) % 16;
        for (int i = 0; i < idxLead; i++) w.B.Add(0);
        var sizes = compOrder.Select(c => byComp[c].Count).ToList();
        var offsets = new List<int>(); int acc = 0; foreach (var s in sizes) { offsets.Add(acc); acc += s; }
        Action<uint> iw = IndexEndianBig ? w.U32 : w.U32Le;            // DLC index is big-endian; stock _000 LE
        iw((uint)sizes.Sum()); iw(IndexVersion); iw((uint)compOrder.Count);
        foreach (var s in sizes) iw((uint)s);
        foreach (var o in offsets) iw((uint)o);
        w.B.AddRange(IndexPad);
        foreach (var c in compOrder)
            foreach (var rr in byComp[c].OrderByDescending(x => x.Id))
            {
                int ci = nidx[rr.Comp], ni = nidx[rr.Name];
                if (rr.Raw == null) w.B.AddRange(StdRecord(rr.Id, (ushort)ci, (ushort)ni));
                else { var bb = (byte[])rr.Raw.Clone(); bb[18] = (byte)(ci >> 8); bb[19] = (byte)ci; bb[24] = (byte)(ni >> 8); bb[25] = (byte)ni; w.B.AddRange(bb); }
            }
        w.U32((uint)w.Count); // trailer = its own file offset (= filelen - 4)
        return w.B.ToArray();
    }

    // Add a mod to compName, keeping names (comp-major) + index consistent. Mirrors
    // recipe_full.add_mod. Never byte-splice a clone: leaves wrong modId/lodId and breaks the
    // browse/register/place identity chain (the cube's prior dropper hang).
    public void AddMod(string compName, ulong modId, ulong arenaId, ulong matvarId,
        IEnumerable<(string shader, ulong spid)> channels, string displayName, ulong? lodId = null, byte lodIdx = 0)
    {
        int ci = Comps.FindIndex(c => c.Name == compName);
        if (ci < 0) throw new ArgumentException("no comp " + compName);
        var comp = Comps[ci];
        var lod = new Lod { Idx = lodIdx, LodId = lodId ?? modId, ArenaId = arenaId };
        var mat = new Matinst { MatvarId = matvarId };
        foreach (var (sh, sp) in channels) mat.Chans.Add(new Chan { Shader = sh, Spid = sp });
        lod.Groups.Add(new List<Matinst> { mat });
        comp.Mods.Add(new Mod { Id = modId, Lods = { lod } });
        // names: insert displayName right before the NEXT comp's name so the table stays comp-major
        int insertAt = ci + 1 < Comps.Count ? Strings.IndexOf(Comps[ci + 1].Name) : Strings.Count;
        Strings.Insert(insertAt, displayName);
        Records.Add(new IndexRecord { Id = modId, Comp = compName, Name = displayName, Raw = null });
    }

    // First index of needle in hay at/after start; requireNulAfter = byte after match must be 0.
    private static int IndexOf(byte[] hay, byte[] needle, int start, bool requireNulAfter)
    {
        int limit = hay.Length - needle.Length - (requireNulAfter ? 1 : 0);
        for (int i = start; i <= limit; i++)
        {
            bool ok = true;
            for (int j = 0; j < needle.Length; j++) if (hay[i + j] != needle[j]) { ok = false; break; }
            if (ok && (!requireNulAfter || hay[i + needle.Length] == 0)) return i;
        }
        return -1;
    }
}
