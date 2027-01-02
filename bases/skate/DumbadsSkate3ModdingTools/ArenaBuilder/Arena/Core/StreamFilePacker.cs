using System.Text;

namespace Arena;

//
// Native replacement for EA "Stream File Tool.exe". Packs a folder of raw .rx2 arenas into the game's
// stream containers (.xsf) + companion tables (.xmm/.xsm/.xss/.xst), for both world DISTs (cPres/cSim/cTex
// tiles + cPres_Global) and DMO banks (cPres_Global). RE'd + validated (StreamFileToolRE:
// streamfile_tool.py round-trips DMO_Global 129/129 rx2 byte-identical; BlackBoxPark repack loads in-game).
//
// Stock exe crashes past ~5 members; this has no such limit. Output is compression=0 (rx2 stored direct),
// what the pipeline asked the exe for (RunProcess passed --compression=0) and what stock world tiles +
// our working DMO banks use.
//
// .xsf (comp=0): file header 0x100 { "SFIL", u32 ver=3, u64 hashId, u32 firstChunk=0x100, u32 1, u32 comp=0,
// u32 0x01000000 }; then per arena a 0x100 chunk header { u64 aid, u32 rx2Len, u32 hdr=0x100, u32 stride =
// align(0x100+rx2Len, 0x100) } followed by the rx2 bytes, zero-padded to stride.
// Companions carry the same u64 hashId. .xst rows derive fully from the rx2 (aid, len, rx2[0x44:0x6C]); .xsm
// stream hashes are FNV-1/64 of the stream name (Global: name+"_"+dist, parent InvalidStringHash; tile: name,
// parent = Global's hash); .xss tile bboxes come from the tile coords in the filename + fixed Y -100..100.
//
public static class StreamFilePacker
{
    private const int Hdr = 0x100;

    // byte helpers
    private static void BE32(List<byte> b, uint v) { b.Add((byte)(v >> 24)); b.Add((byte)(v >> 16)); b.Add((byte)(v >> 8)); b.Add((byte)v); }
    private static void LE32(List<byte> b, uint v) { b.Add((byte)v); b.Add((byte)(v >> 8)); b.Add((byte)(v >> 16)); b.Add((byte)(v >> 24)); }
    private static void BE64(List<byte> b, ulong v) { for (int s = 56; s >= 0; s -= 8) b.Add((byte)(v >> s)); }
    private static void BEF(List<byte> b, float f) { var t = BitConverter.GetBytes(f); Array.Reverse(t); b.AddRange(t); }
    private static void Pad(List<byte> b, int to) { while (b.Count < to) b.Add(0); }
    private static int Align(int v, int a) => (v + a - 1) & ~(a - 1);

    // FNV-1 (NOT 1a) 64-bit, matching the engine's stream-name hash.
    public static ulong Fnv1_64(string s)
    {
        ulong h = 0xcbf29ce484222325UL;
        foreach (byte c in Encoding.ASCII.GetBytes(s)) { h = unchecked(h * 0x100000001b3UL); h ^= c; }
        return h;
    }

    private static uint ReadBE32(byte[] d, int o) => (uint)((d[o] << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3]);

    // .xsf (comp=0, rx2 direct)
    // streamCount = number of streams (tiles + Global) in the whole DIST/bank. The exe writes this at
    // header +0x1C (count in the top byte) into every .xsf of the DIST. A tile claiming 1 stream when the
    // DIST has 17 breaks streaming: the world loads no geometry.
    public static byte[] PackXsf(IReadOnlyList<(ulong aid, byte[] rx2)> members, ulong hashId, int streamCount = 1)
    {
        var o = new List<byte>();
        o.AddRange(Encoding.ASCII.GetBytes("SFIL")); BE32(o, 3); BE64(o, hashId);
        BE32(o, Hdr); BE32(o, 1); BE32(o, 0); BE32(o, (uint)streamCount << 24);
        Pad(o, Hdr);
        foreach (var (aid, rx2) in members)
        {
            // Stride = round up to the next 0x100, always advancing a full block (the exe pads an extra 0x100
            // even when hdr+rx2Len is already 0x100-aligned). Plain Align() left aligned-size members 0x100
            // short, so multi-member tiles corrupt past that chunk and the world loads no geometry.
            int stride = ((Hdr + rx2.Length) / Hdr + 1) * Hdr;
            int chunkStart = o.Count;
            BE64(o, aid); BE32(o, (uint)rx2.Length); BE32(o, (uint)Hdr); BE32(o, (uint)stride);
            Pad(o, chunkStart + Hdr);
            o.AddRange(rx2);
            Pad(o, chunkStart + stride);
        }
        return o.ToArray();
    }

    // Unpack a .xsf back to its members. Handles comp=0 (rx2 direct) and comp=2 (5-slot; refpack-compressed
    // sections decoded via refpackDecode, which callers supply from Arena.Scene's RefPack.Decode).
    // Returns (aid, rx2). comp=0 needs no decode.
    public static IReadOnlyList<(ulong aid, byte[] rx2)> UnpackXsf(byte[] b, Func<byte[], byte[]>? refpackDecode = null)
    {
        var res = new List<(ulong, byte[])>();
        uint first = ReadBE32(b, 0x10); uint comp = ReadBE32(b, 0x18);
        int o = (int)first;
        while (o + 24 <= b.Length)
        {
            ulong aid = 0; for (int i = 0; i < 8; i++) aid = (aid << 8) | b[o + i];
            bool allZero = true; for (int i = 0; i < 24; i++) if (b[o + i] != 0) { allZero = false; break; }
            if (aid == 0 && allZero) break;
            uint plen = ReadBE32(b, o + 8); uint hdr = ReadBE32(b, o + 0x0C); uint stride = ReadBE32(b, o + 0x10);
            int p = o + (int)hdr;
            if (comp == 0)
            {
                res.Add((aid, b[p..(p + (int)plen)]));
            }
            else
            {
                int dp = p + 0x50; var whole = new List<byte>();
                for (int i = 0; i < 5; i++)
                {
                    uint orig = ReadBE32(b, p + i * 16), cs = ReadBE32(b, p + i * 16 + 4), flag = ReadBE32(b, p + i * 16 + 8);
                    if (orig == 0 && cs == 0) continue;
                    var seg = b[dp..(dp + (int)cs)]; dp += (int)cs;
                    bool raw = cs == orig && flag == 0;
                    whole.AddRange(raw ? seg : (refpackDecode ?? throw new InvalidOperationException("comp=2 needs a refpack decoder"))(seg));
                }
                res.Add((aid, whole.ToArray()));
            }
            if (stride == 0) break;
            o += (int)stride;
        }
        return res;
    }

    // companions
    public static byte[] PackXmm(ulong hashId)
    {
        var b = new List<byte>(); b.AddRange(Encoding.ASCII.GetBytes("MMAP")); BE32(b, 3); BE64(b, hashId); BE64(b, 0); return b.ToArray();
    }

    // One record per stream. streams = (streamName, xsfFileSize, chunkCount).
    public static byte[] PackXsm(IReadOnlyList<(string name, int fileSize, int chunkCount)> streams, ulong hashId, string dist)
    {
        string? global = streams.FirstOrDefault(s => s.name.Contains("Global")).name;
        var body = new List<byte>();
        foreach (var (name, fsize, cc) in streams)
        {
            bool isGlobal = name.Contains("Global");
            ulong nameHash = isGlobal ? Fnv1_64(name + "_" + dist) : Fnv1_64(name);
            ulong parent = isGlobal ? Fnv1_64("InvalidStringHash")
                                    : (global != null ? Fnv1_64(global + "_" + dist) : Fnv1_64("InvalidStringHash"));
            var rec = new byte[104];
            void PutBE64(int off, ulong v) { for (int s = 0; s < 8; s++) rec[off + s] = (byte)(v >> (56 - s * 8)); }
            void PutBE32(int off, uint v) { rec[off] = (byte)(v >> 24); rec[off + 1] = (byte)(v >> 16); rec[off + 2] = (byte)(v >> 8); rec[off + 3] = (byte)v; }
            PutBE64(0, nameHash); PutBE64(8, parent); PutBE32(16, 0x80); PutBE32(20, (uint)(fsize - 0x80)); PutBE32(24, (uint)cc);
            var nb = Encoding.ASCII.GetBytes(name); Array.Copy(nb, 0, rec, 28, Math.Min(nb.Length, 0x5c - 0x1c));
            PutBE32(0x5c, 0xFFFFFFFF);
            body.AddRange(rec);
        }
        var b = new List<byte>();
        b.AddRange(Encoding.ASCII.GetBytes("CMAP")); BE32(b, 3); BE64(b, hashId); BE32(b, (uint)streams.Count); BE32(b, 2); BE32(b, 0xDEADC0DE); BE32(b, 0);
        b.AddRange(body); return b.ToArray();
    }

    // One record per non-global tile: bbox + geo box from the tile coords (parsed from the name) + fixed Y.
    public static byte[] PackXss(IReadOnlyList<(string name, int fileSize, int chunkCount)> tiles, ulong hashId, float tileSize = 100f)
    {
        var body = new List<byte>();
        foreach (var (name, _, _) in tiles)
        {
            var (x, z) = ParseTileCoords(name); float h = tileSize * 0.5f, g = tileSize * 0.625f;
            var rec = new List<byte>();
            BE64(rec, Fnv1_64(name)); BE64(rec, 0UL);   // field8 = 0 (matches stock/exe fresh DISTs; not a shared const)
            void V4(float a, float b, float c) { BEF(rec, a); BEF(rec, b); BEF(rec, c); BEF(rec, 1f); }
            V4(x - h, -100f, z - h); V4(x + h, 100f, z + h);   // bbox
            V4(x - g, -100f, z - g); V4(x + g, 100f, z + g);   // geo
            body.AddRange(rec.Take(80));
        }
        var bb = new List<byte>();
        bb.AddRange(Encoding.ASCII.GetBytes("CSPA")); BE32(bb, 3); BE64(bb, hashId); BE32(bb, (uint)tiles.Count); BE32(bb, 0);
        bb.AddRange(body); return bb.ToArray();
    }

    // One 64-byte record per arena; every field derives from the rx2.
    public static byte[] PackXst(IReadOnlyList<byte[]> rx2s, IReadOnlyList<ulong> aids, ulong hashId)
    {
        var body = new List<byte>();
        for (int k = 0; k < rx2s.Count; k++)
        {
            var rx2 = rx2s[k];
            BE64(body, aids[k]); LE32(body, 1788490411u); BE32(body, (uint)rx2.Length);
            body.AddRange(rx2[0x44..0x6C]);                 // 40-byte region
            BE32(body, 0); LE32(body, unchecked((uint)(-939163556)));
        }
        var b = new List<byte>();
        b.AddRange(Encoding.ASCII.GetBytes("ATOC")); BE32(b, 3); BE64(b, hashId); BE32(b, (uint)rx2s.Count); BE32(b, 0);
        b.AddRange(body); return b.ToArray();
    }

    private static (int x, int z) ParseTileCoords(string name)
    {
        var m = System.Text.RegularExpressions.Regex.Match(name, @"_(-?\d+)_(-?\d+)_");
        return m.Success ? (int.Parse(m.Groups[1].Value), int.Parse(m.Groups[2].Value)) : (0, 0);
    }

    // high-level: replaces `Stream File Tool.exe pack --folder=<dist> --type=<pres|sim|tex>`
    //
    // Pack every folderPrefix subfolder of rx2 members under distDir into a sibling <folder>.xsf, and
    // write the 4 <dist>_<label>.{xmm,xsm,xss,xst} companions. distDir basename is the DIST/bank
    // name; label is Pres/Sim/Tex; folderPrefix is cPres_/cSim_/cTex_.
    //
    public static void PackType(string distDir, string label, string folderPrefix, Action<string>? log = null, ulong? hashId = null)
    {
        distDir = Path.GetFullPath(distDir);
        string dist = new DirectoryInfo(distDir).Name;
        var folders = Directory.GetDirectories(distDir)
            .Where(d => Path.GetFileName(d).StartsWith(folderPrefix, StringComparison.OrdinalIgnoreCase))
            .OrderBy(d => TileSortKey(Path.GetFileName(d))).ToList();
        if (folders.Count == 0) return;
        // Container hashId (@0x08, shared by the .xsf + all 4 companions). An internal collection handle,
        // not a name lookup: the runtime binds streams by the fnv1_64 nameHash in the .xsm (see PackXsm),
        // and stock/EA data proves this field is not name-derived (16 differently-named worlds all carry
        // hid 0x1F63CE61 for their empty Tex collection). The stock exe seeds it from uninitialised memory
        // (3 identical runs give 3 different values) so reproducing a specific exe value is impossible and
        // pointless. We emit a deterministic id distinct per (dist, type) so two live collections in one
        // world never share a handle (EA always gives Pres/Sim/Tex distinct hids). Derived from the
        // collection identity string, low 32 bits.
        ulong hid = hashId ?? (Fnv1_64($"{folderPrefix}Global_{dist}") & 0xFFFFFFFFUL);

        var xsmStreams = new List<(string, int, int)>();
        var xssTiles = new List<(string, int, int)>();
        var xstRx2 = new List<byte[]>(); var xstAids = new List<ulong>();

        foreach (var folder in folders)
        {
            string name = Path.GetFileName(folder);
            var members = Directory.GetFiles(folder, "*.rx2")
                .Select(f => (aid: Convert.ToUInt64(Path.GetFileNameWithoutExtension(f), 16), rx2: File.ReadAllBytes(f)))
                .OrderBy(m => m.aid).ToList();
            byte[] xsf = PackXsf(members, hid, folders.Count);
            File.WriteAllBytes(Path.Combine(distDir, name + ".xsf"), xsf);
            xsmStreams.Add((name, xsf.Length, members.Count));
            if (!name.Contains("Global")) xssTiles.Add((name, xsf.Length, members.Count));
            foreach (var (aid, rx2) in members) { xstAids.Add(aid); xstRx2.Add(rx2); }
        }
        File.WriteAllBytes(Path.Combine(distDir, $"{dist}_{label}.xmm"), PackXmm(hid));
        File.WriteAllBytes(Path.Combine(distDir, $"{dist}_{label}.xsm"), PackXsm(xsmStreams, hid, dist));
        File.WriteAllBytes(Path.Combine(distDir, $"{dist}_{label}.xss"), PackXss(xssTiles, hid));
        File.WriteAllBytes(Path.Combine(distDir, $"{dist}_{label}.xst"), PackXst(xstRx2, xstAids, hid));
        log?.Invoke($"[StreamFilePacker] {dist} {label}: packed {folders.Count} stream(s), {xstAids.Count} arena(s) (native, comp=0).");
    }

    private static ulong Lookup8Or(string s)
    {
        try { return Lookup8Hash.HashString(s); } catch { return Fnv1_64(s); }
    }

    private static (int, int, int) TileSortKey(string name)
    {
        if (name.Contains("Global")) return (0, 0, 0);
        var m = System.Text.RegularExpressions.Regex.Match(name, @"_(-?\d+)_(-?\d+)_");
        return m.Success ? (1, int.Parse(m.Groups[2].Value), int.Parse(m.Groups[1].Value)) : (1, 0, 0);
    }
}
