using System.Numerics;
using System.Reflection;
using Arena.Dlc.Outputs;

namespace Arena.Dlc.Modules.DmoRecipe;

//
// Emits the skate.create object-dropper recipe for custom DMOs. Proven mechanism (two workflows,
// verified vs stock bytes + recomp): a superset dynamic_db_*.recipe (stock 7-comp base + each custom
// mod) shipped in the DLC big alongside the loose rx2. No bank, no worlddmo, no custom world. Retail
// creator DLC (dynamic_db_..._015, a 9-comp superset) is the reference: 17 DLC dropper objects =
// superset recipe + 17 loose rx2, zero vault banks.
//
public static class DmoDropperRecipeBuilder
{
    // Category: fe_park category folder (dmo_boxes/dmo_bins/...) = DMO delivery folder.
    // ModelId: T03: dropper model guid (recipe modId / index key), from the rx2 chain.
    // ArenaId: T07: loose rx2 filename guid the engine loads geometry from.
    public sealed record RecipeDmo(string Category, ulong ModelId, ulong ArenaId, string DisplayName);

    public sealed record Result(bool Succeeded, string? RecipePath, IReadOnlyList<Diagnostic> Diagnostics);

    // DLC merge slot for the superset recipe. Game applies dynamic_db recipes replace-by-highest, so
    // the emitted slot must be above every installed recipe. Embedded base is the highest retail recipe
    // (play DLC _017, a 141-mod 9-comp superset already containing creator _015), so we emit _018. If a
    // higher custom recipe is ever installed, rebase the embedded base on it and bump this slot.
    public const int DefaultSlot = 18;
    private const string NameToken = "dynamic_db_x946ad45d";
    private const string BaseResourceSuffix = "dynamic_db_dropper_base.recipe";

    // fe_park category folder -> recipe comp name (the 7 stock DMO comps).
    private static readonly Dictionary<string, string> CompMap = new(StringComparer.OrdinalIgnoreCase)
    {
        ["dmo_boxes"] = "DMO_Boxes", ["dmo_bins"] = "DMO_Bins", ["dmo_barriers"] = "DMO_Barriers",
        ["dmo_misc"] = "DMO_Misc", ["dmo_rails"] = "DMO_Rails", ["dmo_ramps"] = "DMO_Ramps",
        ["dmo_tables"] = "DMO_Tables",
    };

    public static Result Build(IReadOnlyList<RecipeDmo> dmos, string stagingDataDir, int slot = DefaultSlot)
    {
        var diags = new List<Diagnostic>();
        if (dmos.Count == 0) return new Result(true, null, diags);

        byte[] baseBytes;
        try { baseBytes = LoadEmbeddedBase(); }
        catch (Exception ex) { diags.Add(new(DiagnosticLevel.Error, "DmoRecipe", $"embedded base recipe missing: {ex.Message}")); return new Result(false, null, diags); }

        DynamicRecipeDb db;
        try { db = DynamicRecipeDb.Parse(baseBytes); }
        catch (Exception ex) { diags.Add(new(DiagnosticLevel.Error, "DmoRecipe", $"base recipe parse failed: {ex.Message}")); return new Result(false, null, diags); }

        int added = 0;
        var seen = new HashSet<ulong>();
        var accepted = new List<RecipeDmo>();   // DMOs actually added to the recipe (toc must match exactly)
        foreach (var d in dmos)
        {
            if (!seen.Add(d.ArenaId)) continue;
            if (!CompMap.TryGetValue(d.Category, out var comp)) comp = "DMO_Misc";
            var target = db.Comps.FirstOrDefault(c => c.Name == comp);
            if (target is null || target.Mods.Count == 0)
            {
                diags.Add(new(DiagnosticLevel.Warning, "DmoRecipe", $"no template mod in comp '{comp}' for '{d.DisplayName}' — skipped."));
                continue;
            }
            // Clone a same-comp template mod's material (matvarId + texture channels). Dropper preview
            // uses these; the placed object's geometry + material come from the loose rx2, so cloning a
            // real stock material keeps the preview valid without re-deriving spids. Never byte-splice a
            // whole clone (leaves wrong modId/lodId, the cube's prior dropper-dangling hang).
            var tLod = target.Mods[0].Lods[0];
            var tMat = tLod.Groups[0][0];
            var chans = tMat.Chans.Select(c => (c.Shader, c.Spid)).ToList();
            // deterministic lodId (stock lodIds are distinct hashes, not the modId).
            ulong lodId = unchecked((BitOperations.RotateLeft(d.ModelId, 32) ^ d.ArenaId) * 0x9E3779B97F4A7C15UL);
            db.AddMod(comp, d.ModelId, d.ArenaId, tMat.MatvarId, chans, d.DisplayName, lodId, tLod.Idx);
            diags.Add(new(DiagnosticLevel.Info, "DmoRecipe", $"recipe += [{comp}] {d.DisplayName} modId=0x{d.ModelId:x16} arenaId=0x{d.ArenaId:x16}"));
            accepted.Add(d);
            added++;
        }
        if (added == 0) return new Result(true, null, diags);

        byte[] outBytes;
        try { outBytes = db.Build(); }
        catch (Exception ex) { diags.Add(new(DiagnosticLevel.Error, "DmoRecipe", $"recipe build failed: {ex.Message}")); return new Result(false, null, diags); }

        string dir = Path.Combine(stagingDataDir, "content", "recipe", "dynamic");
        Directory.CreateDirectory(dir);
        string path = Path.Combine(dir, $"{NameToken}_{slot:000}.recipe");
        File.WriteAllBytes(path, outBytes);
        diags.Add(new(DiagnosticLevel.Info, "DmoRecipe",
            $"emitted superset dropper recipe {Path.GetFileName(path)} ({db.Comps.Sum(c => c.Mods.Count)} mods, {outBytes.Length} B, +{added} custom)."));

        // Companion STOC toc, required alongside the recipe (recipe without toc crashes at world load).
        // Format: "STOC" + u32 version(1) + u32 count@8 + u32 pad + count * 16B records
        // {arenaId u64 BE, mainMem u32 BE = rx2@0x44, gfx u32 BE = rx2@0x54}. Append one record per custom
        // DMO (sizes read from the staged rx2 DmoDeliver wrote before us) and bump count; leave stock
        // records untouched (append-at-end; engine looks up by arenaId, order-independent, verified vs stock).
        try
        {
            string tocPath = Path.Combine(dir, $"{NameToken}_{slot:000}.toc");
            byte[] tocBytes = BuildToc(stagingDataDir, accepted, out int tocAdded, diags);
            File.WriteAllBytes(tocPath, tocBytes);
            uint tocCount = ((uint)tocBytes[8] << 24) | ((uint)tocBytes[9] << 16) | ((uint)tocBytes[10] << 8) | tocBytes[11];
            diags.Add(new(DiagnosticLevel.Info, "DmoRecipe",
                $"emitted companion toc {Path.GetFileName(tocPath)} ({tocCount} entries, {tocBytes.Length} B, +{tocAdded} custom)."));
        }
        catch (Exception ex)
        {
            diags.Add(new(DiagnosticLevel.Error, "DmoRecipe", $"toc build failed: {ex.Message}"));
            return new Result(false, path, diags);
        }
        return new Result(true, path, diags);
    }

    private const string BaseTocSuffix = "dynamic_db_dropper_base.toc";

    // Appends a 16-byte {arenaId, mainMem, gfx} record per custom DMO to the embedded base toc and bumps
    // the count. mainMem/gfx read from the staged rx2 header (@0x44 / @0x54) DmoDeliver wrote.
    // accepted = exactly the DMOs added to the recipe, so toc and recipe stay in lockstep.
    private static byte[] BuildToc(string stagingDataDir, IReadOnlyList<RecipeDmo> accepted,
        out int added, List<Diagnostic> diags)
    {
        added = 0;
        var toc = new List<byte>(LoadEmbeddedResource(BaseTocSuffix));
        foreach (var d in accepted)
        {
            string cat = CompMap.ContainsKey(d.Category) ? d.Category : "dmo_misc";
            string rx2 = Path.Combine(stagingDataDir, "content", "dynamic", "model", "dynamic", cat, $"0x{d.ArenaId:x16}.rx2");
            if (!File.Exists(rx2))
            {
                diags.Add(new(DiagnosticLevel.Error, "DmoRecipe", $"toc: staged rx2 not found for '{d.DisplayName}': {rx2}"));
                throw new FileNotFoundException(rx2);
            }
            byte[] hdr = new byte[0x58];
            using (var fs = File.OpenRead(rx2)) { int r = fs.Read(hdr, 0, hdr.Length); if (r < 0x58) throw new InvalidDataException($"rx2 too small: {rx2}"); }
            uint mainMem = (uint)((hdr[0x44] << 24) | (hdr[0x45] << 16) | (hdr[0x46] << 8) | hdr[0x47]);
            uint gfx = (uint)((hdr[0x54] << 24) | (hdr[0x55] << 16) | (hdr[0x56] << 8) | hdr[0x57]);
            void U64(ulong v) { for (int s = 56; s >= 0; s -= 8) toc.Add((byte)(v >> s)); }
            void U32(uint v) { toc.Add((byte)(v >> 24)); toc.Add((byte)(v >> 16)); toc.Add((byte)(v >> 8)); toc.Add((byte)v); }
            U64(d.ArenaId); U32(mainMem); U32(gfx);
            added++;
        }
        uint count = (uint)((toc[8] << 24) | (toc[9] << 16) | (toc[10] << 8) | toc[11]);
        count += (uint)added;
        toc[8] = (byte)(count >> 24); toc[9] = (byte)(count >> 16); toc[10] = (byte)(count >> 8); toc[11] = (byte)count;
        return toc.ToArray();
    }

    private static byte[] LoadEmbeddedResource(string suffix)
    {
        var asm = Assembly.GetExecutingAssembly();
        string name = asm.GetManifestResourceNames()
                          .FirstOrDefault(n => n.EndsWith(suffix, StringComparison.OrdinalIgnoreCase))
                      ?? throw new FileNotFoundException(suffix);
        using var s = asm.GetManifestResourceStream(name) ?? throw new FileNotFoundException(name);
        using var ms = new MemoryStream();
        s.CopyTo(ms);
        return ms.ToArray();
    }

    private static byte[] LoadEmbeddedBase()
    {
        var asm = Assembly.GetExecutingAssembly();
        string name = asm.GetManifestResourceNames()
                          .FirstOrDefault(n => n.EndsWith(BaseResourceSuffix, StringComparison.OrdinalIgnoreCase))
                      ?? throw new FileNotFoundException(BaseResourceSuffix);
        using var s = asm.GetManifestResourceStream(name) ?? throw new FileNotFoundException(name);
        using var ms = new MemoryStream();
        s.CopyTo(ms);
        return ms.ToArray();
    }
}
