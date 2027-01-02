using Arena.Dlc.Builders;
using Arena.Dlc.Inputs;
using Arena.Dlc.Modules.DlcManifest.Vlt;
using Arena.Dlc.Outputs;

namespace Arena.Dlc.Modules.DlcManifest;

// DLC manifest output. .vlt = binary vault the engine reads at boot; .bin =
// companion string/data pool. Shipping naming: dlc_<package_slug>_minimal.{vlt,bin}.
public sealed record ManifestArtifacts
{
    public required string PackageSlug { get; init; }
    public required IReadOnlyList<DlcSpec> MapSpecs { get; init; }
    // String/blob pool referenced by the VLT. Always written; ready after PreparePool.
    public required byte[] BinFile { get; init; }
    // Vault bytes. Null until Build produces real bytes.
    public byte[]? VltFile { get; init; }
}

// Builds the DLC manifest pair (.vlt + .bin) from a PackageInput. The pair tells the engine:
// - package category/filter/listing keys
// - each map's WorldStreamName, BIG mount, HAL display strings, FE image
// - audio bigfile descriptors (so DLC unload releases per-DLC audio)
// - spawn/locator/progression cross-references
//
// Retail equivalent: MinimalDlcBuilder.Arena.Dlc.WriteAllOutputFiles (~30 VLT
// collection rows). Split here into:
// PreparePool - derives DlcSpecs + lays out the BinPool. Produces the BIN file.
// Build       - writes the VLT bytes by emitting each collection row.
public static class DlcManifestVltBuilder
{
    // Derive DlcSpecs + lay out the BinPool string table. No disk I/O. VltFile = null.
    public static ManifestArtifacts PreparePool(PackageInput input)
    {
        ArgumentNullException.ThrowIfNull(input);
        if (input.Maps.Count == 0)
            throw new InvalidOperationException("PackageInput has no maps to derive specs from.");

        // Derive per-map specs.
        var specs = new List<DlcSpec>(input.Maps.Count);
        foreach (var m in input.Maps)
            specs.Add(DlcSpec.FromMapInput(m, input.Prefix));

        // Same rationale as Build() below: package-level slug always derives
        // from PackageName, never from a single DIST.
        string packageSlug = DlcSpec.ToSlug(input.PackageName);
        if (string.IsNullOrWhiteSpace(packageSlug))
            throw new InvalidOperationException("Package slug is empty (PackageName produced nothing).");

        // Lay out the BinPool with strings the VLT collection rows reference.
        // Seeded with strings retail manifests always include.
        var pool = new BinPoolBuilder();
        // Always-present strings (offsets ignored here; VLT writer references by name).
        pool.AddString(input.PackageName);
        foreach (var s in specs)
        {
            pool.AddString(s.WorldStreamName);
            pool.AddString($"world{s.WorldStreamName}.big");
            pool.AddString(s.WorldHalName);
            pool.AddString(s.LocationHalName);
            pool.AddString(s.LocationDescHalName);
            pool.AddString(s.LocationHelperHalName);
            pool.AddString(s.MapCategoryKey);
            pool.AddString(s.MapFilterKey);
            pool.AddString(s.MapListingProgressionKey);
            pool.AddString(s.DistKey);
            pool.AddString(s.DisplayName);
            pool.AddString(s.DescriptionText);
            if (!string.IsNullOrEmpty(s.SectionLabel)) pool.AddString(s.SectionLabel);
            if (!string.IsNullOrEmpty(s.FeLocationImageVaultPath)) pool.AddString(s.FeLocationImageVaultPath);
            pool.AddString(s.SkyBoxModelPath);
            pool.AddString(s.SkyBoxTexturePath);
        }

        return new ManifestArtifacts
        {
            PackageSlug = packageSlug,
            MapSpecs = specs,
            BinFile = pool.BuildBinFile(),
            VltFile = null,
        };
    }

    // Build the full manifest pair. Composes world + fe_locations + map_category
    // + map_filter + map_listing + dlc_mapping rows, hands them to the VLT writer,
    // returns the assembled bytes + per-map specs.
    //
    // Rows emitted:
    // one world + one fe_locations per map
    // one map_category (parent=world) per package
    // one offline map_filter (parent=default_dlc)
    // one online map_filter (parent=freeskate_locations) + matching map_listing (Online->Freeskate)
    // one offline map_listing (parent=progression_locations), ordering=7 (retail)
    // one dlc_mapping per package
    public static ManifestArtifacts Build(
        PackageInput input,
        out IReadOnlyList<Diagnostic> diagnostics)
    {
        ArgumentNullException.ThrowIfNull(input);
        var diagList = new List<Diagnostic>();

        if (input.Maps.Count == 0)
            throw new InvalidOperationException("PackageInput has no maps to build a manifest for.");

        var specs = new List<DlcSpec>(input.Maps.Count);
        foreach (var m in input.Maps)
            specs.Add(DlcSpec.FromMapInput(m, input.Prefix));

        // Package-level identifiers derive from PackageName, never the DIST slug.
        // Original PackageSpec.Build only falls back to the DIST slug when no
        // packageOverride is given; the editor's export prompt always provides one.
        // Using the DIST slug instead breaks the language-pack filename pattern
        // (LANGUAGE_English_<slug>_*.BIN) and the in-game category title, since the
        // engine cross-references these against PackageName-derived keys.
        string packageSlug = DlcSpec.ToSlug(input.PackageName);
        if (string.IsNullOrWhiteSpace(packageSlug))
            throw new InvalidOperationException("Package slug is empty (PackageName produced nothing).");

        string categoryKey = packageSlug + "dlc";
        string filterKey = packageSlug + "dlc";
        string listingKey = "progression_locations_dlc_" + packageSlug;
        string categoryDisplayHal = "ID_MAP_CATEGORY_" + packageSlug.ToUpperInvariant();
        string filterHelperHal = "ID_MAP_HELPER_" + packageSlug.ToUpperInvariant();

        // Lay out the BinPool. Track pointer offsets per map for the row builders.
        var bin = new BinPoolBuilder();
        uint filterNamePtr = bin.AddString(filterKey);
        uint categoryNamePtr = bin.AddString(categoryKey);
        uint dispPtr = bin.AddString(categoryDisplayHal);
        uint helperPtr = bin.AddString(filterHelperHal);

        // Per-map BinPool slots used by world + fe_locations + dlc_mapping.
        var perMap = new List<MapBinSlots>(input.Maps.Count);
        foreach (var s in specs)
        {
            perMap.Add(new MapBinSlots
            {
                Spec = s,
                WorldNamePtr      = bin.AddString(s.WorldKey),
                WorldHalPtr       = bin.AddString(s.WorldHalName),
                LocHalPtr         = bin.AddString(s.LocationHalName),
                LocDescPtr        = bin.AddString(s.LocationDescHalName),
                WorldStreamPtr    = bin.AddString(s.WorldStreamName),
                WorldBigPtr       = bin.AddString($"world{s.WorldStreamName}.big"),
                ShortNamePtr      = bin.AddString(s.ShortName),
                SpawnPtr          = bin.AddString($"Z_{s.Slug}_Start"),
                SkyBoxModelPtr    = bin.AddString(s.SkyBoxModelPath),
                SkyBoxTexturePtr  = bin.AddString(s.SkyBoxTexturePath),
                WorldRef16Off     = bin.AddBlob(VltBinHelpers.BuildClassRef16(s.WorldKey)),
            });
        }
        bool useSubsections = specs.Any(m => !string.IsNullOrWhiteSpace(m.SectionLabel));
        List<string> orderedSectionSlugs = !useSubsections
            ? new List<string>()
            : specs
                .Select(m => string.IsNullOrWhiteSpace(m.SectionLabel) ? "default" : DlcSpec.ToSlug(m.SectionLabel))
                .Distinct(StringComparer.Ordinal)
                .OrderBy(s => s, StringComparer.Ordinal)
                .ToList();

        // map_filter Listing target: 24-byte typed RefSpec at fixup-time
        uint listingRefOff = bin.AddBlob(VltBinHelpers.BuildRefSpec24("map_filter", filterKey));

        // Offline Lua filter source string + 16-byte tCompiledLua descriptor.
        string offlineLua = BuildOfflineFilterLua(specs);
        uint offlineSrcOff = bin.AddString(offlineLua);
        uint offlineNulOff = offlineSrcOff + (uint)System.Text.Encoding.ASCII.GetByteCount(offlineLua);
        uint filterDescOff = bin.AddBlob(VltBinHelpers.BuildLuaDescriptor(offlineSrcOff, offlineNulOff));

        // Per-map FE layout struct (12 bytes; PtrN-fixed-up at runtime).
        foreach (var m in perMap)
            m.FeLayoutOffset = bin.AddBlob(VltBinHelpers.BuildFeLayout(m.WorldNamePtr, m.SpawnPtr, m.LocHalPtr));

        // Online combined filter (one row covers every map in the package via OR'd Lua).
        string combinedFilterKey  = "freeskate_locations_" + filterKey;
        string combinedListingKey = "online_freeskate_" + filterKey;
        uint combinedFilterNamePtr = bin.AddString(combinedFilterKey);
        string onlineLua = BuildOnlineFilterLua(specs);
        uint onlineSrcOff = bin.AddString(onlineLua);
        uint onlineNulOff = onlineSrcOff + (uint)System.Text.Encoding.ASCII.GetByteCount(onlineLua);
        // Stock freeskate filters ship 12 zero bytes (no Lua source on disk).
        // We mirror that, but the engine's ITER 20 fix requires PtrN fixups
        // here (wired in the binFixups list below).
        uint combinedFilterDescOff = bin.AddBlob(new byte[12]);
        uint combinedListingRefOff = bin.AddBlob(VltBinHelpers.BuildRefSpec24("map_filter", combinedFilterKey));

        // DMOBanks: retail Danny Way world/dlc_dw_megacompound ships four dmo_banks
        // RefSpecs (see VltBinHelpers.BuildDannyWayMegacompoundDmoBanksArray). One shared
        // bin blob for all maps (matches single-world DLC layout). With a custom DMO bank,
        // append a 5th RefSpec to the "flatcube" dmo_banks row so the world's object-dropper
        // loads content/world/dmo/DMO_FlatCube/.
        bool hasCustomDmoBank = input.Maps.Any(mp => Modules.Dmo.DmoLooseScanner.Scan(mp.DistFolderPath).Count > 0);
        uint dmoBanksSharedOff = bin.AddBlob(hasCustomDmoBank
            ? VltBinHelpers.BuildDmoBanksArrayWithCustom("flatcube")
            : VltBinHelpers.BuildDannyWayMegacompoundDmoBanksArray());

        // Per-map FE map info + audio data + DMO banks + map icon offset blobs.
        var worldMapCategoryRef24ByKey = new Dictionary<string, uint>(StringComparer.Ordinal);
        foreach (var m in perMap)
        {
            // FE map panel bounds: retail "downtown" profile.
            m.FeMapInfoOff = bin.AddBlob(VltBinHelpers.BuildTMapInfo(
                boundMaxX: 2050, boundMinX: -850,
                boundMaxY: 1050, boundMinY: -1250,
                tileX: 512, tileY: 512));
            m.FeMapTextureKeyPtr = bin.AddString("map1024");

            // Dedicated zero blobs: caching slots guaranteed-zero so the engine's
            // audio path doesn't deref garbage.
            m.AudioDataOff = bin.AddBlob(new byte[24]);
            m.DmoBanksOff = dmoBanksSharedOff;
            m.FeMapIconOffsetOff = bin.AddBlob(new byte[8]);

            // map_category world-ref (24B), shared across maps with same category key.
            // Must be the package-level category key (testpkgdlc), NOT the per-DIST
            // MapCategoryKey (underpasstrueskatedlc). The engine resolves world rows'
            // MapCategory ref against the one map_category row this package emits
            // (keyed by categoryKey). Hashing the per-DIST key generated a Lookup8
            // pointing at a non-existent row -> World.MapCategory binds NULL ->
            // online filter chain drops the entry. Verified vs MinimalDlcBuilder
            // /Arena.Dlc.cs:192-199 (ResolveMapCategoryKeyForMap returns pkg.CategoryKey
            // single-section, pkg.CategoryKey + "_" + sectionSlug multi-section).
            string mapCatKey = useSubsections
                ? categoryKey + "_" + (string.IsNullOrWhiteSpace(m.Spec.SectionLabel)
                    ? "default"
                    : DlcSpec.ToSlug(m.Spec.SectionLabel))
                : categoryKey;
            if (!worldMapCategoryRef24ByKey.TryGetValue(mapCatKey, out uint worldMapCatRef24))
            {
                worldMapCatRef24 = bin.AddBlob(VltBinHelpers.BuildMapCategoryWorldRef24(mapCatKey));
                worldMapCategoryRef24ByKey[mapCatKey] = worldMapCatRef24;
            }
            m.WorldMapCategoryRef24 = worldMapCatRef24;

            // Per-map fe_locations.MapCategory ref (24B). Third field is the
            // fe_location's World: bind to the shared per-DIST WorldKey so every
            // locator points at the one world row (stock: fe_locations.World ->
            // world/dist_downtown).
            m.FeMapCategoryRef24 = bin.AddBlob(VltBinHelpers.BuildMapCategoryFeLocationsRef24(mapCatKey, m.Spec.WorldKey));
        }

        // Bin fixups. Mirrors retail: filter descriptor src/nul pointers +
        // per-map FE layout slots + per-map FE map info texture key.
        var binFixups = new List<(uint fixupOffset, uint ptrValue)>
        {
            (filterDescOff, offlineSrcOff),
            (filterDescOff + 8u, offlineNulOff),
            (combinedFilterDescOff, onlineSrcOff),
            (combinedFilterDescOff + 8u, onlineNulOff),
        };
        foreach (var m in perMap)
        {
            binFixups.Add((m.FeLayoutOffset, m.WorldNamePtr));
            binFixups.Add((m.FeLayoutOffset + 4u, m.SpawnPtr));
            binFixups.Add((m.FeLayoutOffset + 8u, m.LocHalPtr));
            // tMapInfo's first 4 bytes are a key-pointer slot.
            binFixups.Add((m.FeMapInfoOff, m.FeMapTextureKeyPtr));
        }

        string psgFrameworkKey = "dlc_" + packageSlug.ToLowerInvariant();

        // Compose collection rows in canonical retail emit order.
        var rows = new List<CollectionBlob>();

        // BIN POOL ORDERING matches MinimalDlcBuilder/Arena.Dlc.cs:212-292
        // byte-for-byte. World rows first, then per-map worldpainter + aud rows
        // interleave with their bin blobs in this exact sequence:
        //
        // world row (no new bin)
        // wpLayoutOff = 40 zero bytes
        // worldpainter row
        // emitterFilesOff = ArrayHeader(typeSize=4)
        // nisSpeechOff = 24 zero bytes
        // aud_worlddata row
        // "data/audio/english/" string  (first per-map iter defines the offset,
        // "" string                      others append fresh copies; BinPool
        // aud_bigfiles row               doesn't dedup)
        //
        // Earlier shape pulled the audio strings + array headers out of this loop
        // (and added PSG blobs in the same loop); the resulting offsets diverged
        // from retail enough to break offline freeskate registration. Match retail
        // order exactly.
        // World-level rows (world/worldpainter/aud_worlddata/aud_bigfiles) emitted
        // once per physical DIST (keyed by WorldKey). Locators of the same DIST
        // share one world; a second world row with the same key = duplicate
        // collection key = invalid vault. fe_locations (below) stay per-locator.
        var emittedWorlds = new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in perMap)
        {
            if (!emittedWorlds.Add(m.Spec.WorldKey))
                continue;

            rows.Add(VltRowBuilders.BuildWorldCollection(
                m.Spec, m.WorldNamePtr, m.WorldHalPtr, m.WorldStreamPtr, m.ShortNamePtr,
                m.WorldBigPtr, m.WorldStreamPtr, m.WorldMapCategoryRef24, m.FeMapInfoOff,
                m.SkyBoxModelPtr, m.SkyBoxTexturePtr, m.AudioDataOff, m.DmoBanksOff, m.FeMapIconOffsetOff));

            // worldpainter_fe_location_triggers (registers freeskate trigger volumes)
            m.WpLayoutOff = bin.AddBlob(new byte[40]);
            rows.Add(VltAudRowBuilders.BuildWorldPainterFeLocationTriggersCollection(m.Spec.WorldKey, m.WpLayoutOff));

            // aud_worlddata: engine audio sees the world
            m.EmitterFilesArrayOff = bin.AddBlob(VltBinHelpers.BuildEmptyArrayHeader(4));
            m.NisSpeechRefOff = bin.AddBlob(new byte[24]);
            rows.Add(VltAudRowBuilders.BuildAudWorldDataCollection(m.Spec.WorldKey, m.EmitterFilesArrayOff, m.NisSpeechRefOff));

            // aud_bigfiles (DLC audio cleanup chain anchor).
            uint defaultAudioPathPtr = bin.AddString("data/audio/english/");
            uint emptyStringPtr = bin.AddString("");
            rows.Add(VltAudRowBuilders.BuildAudBigfilesCollection(m.Spec.WorldKey, defaultAudioPathPtr, emptyStringPtr));
        }

        rows.Add(VltRowBuilders.BuildMapCategoryCollection(
            categoryKey, "world", categoryNamePtr, dispPtr, sortKey: 20000u));
        if (useSubsections)
        {
            for (int i = 0; i < orderedSectionSlugs.Count; i++)
            {
                string sectionSlug = orderedSectionSlugs[i];
                string childKey = $"{categoryKey}_{sectionSlug}";
                uint childNamePtr = bin.AddString(childKey);
                uint childDisplayPtr = bin.AddString(BuildMapSectionDisplayHalId(packageSlug, sectionSlug));
                uint sortKey = (uint)(20100 + i * 100);
                rows.Add(VltRowBuilders.BuildMapCategoryCollection(
                    childKey, categoryKey, childNamePtr, childDisplayPtr, sortKey));
            }
        }

        foreach (var m in perMap)
        {
            // Match MinimalDlcBuilder/Arena.Dlc.cs:313: with no FE image configured,
            // original points Image at an empty string in the bin pool (NOT NULL).
            // Bin pool dedupes "" so subsequent blobs stay stable; the Text resolver
            // reads "" and skips image lookup. Passing 0u would resolve Image to
            // garbage at bin[0].
            uint feImgPtr = string.IsNullOrWhiteSpace(m.Spec.FeLocationImageVaultPath)
                ? bin.AddString(string.Empty)
                : bin.AddString(m.Spec.FeLocationImageVaultPath);
            rows.Add(VltRowBuilders.BuildFeLocationsCollection(
                m.Spec, m.FeLayoutOffset, m.LocDescPtr, feImgPtr, m.FeMapCategoryRef24, m.WorldRef16Off));
        }

        rows.Add(VltRowBuilders.BuildMapFilterCollection(
            filterKey, "default_dlc", filterNamePtr, helperPtr, filterDescOff,
            input.Maps.Count == 1 ? perMap[0].WorldHalPtr : dispPtr));

        rows.Add(VltRowBuilders.BuildMapFilterCollection(
            combinedFilterKey, "freeskate_locations", combinedFilterNamePtr, helperPtr, combinedFilterDescOff,
            input.Maps.Count == 1 ? perMap[0].WorldHalPtr : dispPtr,
            exactInstanceFlags: true));

        rows.Add(VltRowBuilders.BuildMapListingCollection(
            listingKey, "progression_locations", listingRefOff, ordering: 7));

        rows.Add(VltRowBuilders.BuildDlcMappingCollection(packageSlug, bin));

        // progression_summary_group: framework anchor + per-map entries.
        // Bin blobs per entry added inside this loop (not earlier) to match
        // MinimalDlcBuilder/Arena.Dlc.cs:354-401: retail emits these late, after
        // map_category / fe_locations / dlc_mapping.
        rows.Add(VltAudRowBuilders.BuildProgressionSummaryGroupAnchor(psgFrameworkKey));
        ushort psgOrder = 14;  // unique-ish ordering; retail DW=13.
        // One career-summary entry per physical DIST (keyed by WorldSlug), not
        // per freeskate locator; challenges roll up to the world.
        var emittedSummaryWorlds = new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in perMap)
        {
            if (!emittedSummaryWorlds.Add(m.Spec.WorldKey))
                continue;
            string entryKey = m.Spec.WorldSlug + "_dlc";
            m.PsgChallengeGroupArrayOff = bin.AddBlob(VltBinHelpers.BuildEmptyArrayHeader(16));
            m.PsgIconRef16Off = bin.AddBlob(VltBinHelpers.BuildClassRef16("teleport"));
            m.PsgTitlePtr = bin.AddString("ID_DLC_" + m.Spec.WorldSlug.ToUpperInvariant() + "_SUMMARY_TITLE");
            rows.Add(VltAudRowBuilders.BuildProgressionSummaryGroupEntry(
                entryKey, psgFrameworkKey,
                m.PsgChallengeGroupArrayOff, m.PsgIconRef16Off, m.PsgTitlePtr,
                psgOrder));
        }

        rows.Add(VltRowBuilders.BuildMapListingCollection(
            combinedListingKey, "online_freeskate", combinedListingRefOff, ordering: 11,
            exactInstanceFlags: true));

        // Full DMO registration: all vault rows re-enabled (2026-08-12, user request).
        // Freeskate (in-world LB+B) dropper palette is per-world and bank-driven
        // (observed: University's dropper carries only its 3 boxes). Emit the whole
        // registration set and deliver the world DMO bank (orchestrator 7-bank):
        // dmo_models          - AssetID = T07 (loose rx2 filename); name/category registry, apple_lw shape.
        // fe_park_demo_models - modelID = T03 (model guid = recipe <mod id>); curated palette entry.
        // dmo_banks           - one per package, key "flatcube" (matches the world's DMOBanks RefSpec from
        // BuildDmoBanksArrayWithCustom), bankName = delivered content/world/dmo/<BankName>
        // folder. Per-world freeskate palette source.
        // Loose rx2 + superset recipe (orchestrator 7-recipe) still drive skate.create.
        // Enable everything, test in-game, trim whatever proves unnecessary.
        int dmoCount = 0;
        var seenDmoAssets = new HashSet<ulong>();
        foreach (var map in input.Maps)
            foreach (var dmo in Modules.Dmo.DmoLooseScanner.Scan(map.DistFolderPath))
            {
                if (!seenDmoAssets.Add(dmo.AssetId)) continue;
                rows.Add(DmoVaultRows.BuildDmoModelRow(bin, dmo.DmoModelKey, dmo.AssetId, dmo.DmoModelKey));
                rows.Add(DmoVaultRows.BuildFeParkDemoModelRow(bin, dmo.DemoModelKey, dmo.ModelId));
                dmoCount++;
            }

        // dmo_banks row (per-package). Key "flatcube" must match
        // BuildDmoBanksArrayWithCustom("flatcube") above; bankName = built bank folder
        // under the DIST (<DIST>/dmo_banks/<BankName>/, delivered to
        // content/world/dmo/<BankName>/ by the orchestrator).
        string? dmoBankName = null;
        foreach (var map in input.Maps)
        {
            string bankRoot = Path.Combine(map.DistFolderPath.Trim().Trim('"'), "dmo_banks");
            if (Directory.Exists(bankRoot))
            {
                var b = Directory.GetDirectories(bankRoot).Select(Path.GetFileName).FirstOrDefault();
                if (!string.IsNullOrEmpty(b)) { dmoBankName = b; break; }
            }
        }
        if (dmoBankName is not null)
            rows.Add(DmoVaultRows.BuildDmoBankRow(bin, "flatcube", dmoBankName));

        if (dmoCount > 0)
            diagList.Add(new Diagnostic(DiagnosticLevel.Info, "DlcManifest",
                $"Registered {dmoCount} DMO(s): dmo_models + fe_park_demo_models rows" +
                (dmoBankName is not null ? $" + dmo_banks row (bank '{dmoBankName}')" : "") +
                " + recipe/loose-rx2. (ALL DMO vault paths enabled.)"));

        // Assemble the .vlt. DepN chunk must reference the same
        // dlc_<slug>_minimal.{vlt,bin} filename token used on disk, not the display
        // name. The engine reads DepN to find the sibling .bin; a mismatch makes BIN
        // load fail at boot. Match MinimalDlcBuilder/PackageSpec.Build:41:
        // pkg.PackageName is the synthesized "<prefix>_<slug>_minimal" token.
        string packageFileName = $"{DlcSpec.ToSlug(input.Prefix)}_{packageSlug}_minimal";
        string vltFileName = packageFileName + ".vlt";
        string binFileName = packageFileName + ".bin";
        byte[] vltBytes = VltFileWriter.BuildVltWithCollections(vltFileName, binFileName, rows, binFixups);
        byte[] binBytes = bin.BuildBinFile();

        diagList.Add(new Diagnostic(DiagnosticLevel.Info, "DlcManifest",
            $"Built manifest: {rows.Count} VLT rows, {binBytes.Length}B BIN, {vltBytes.Length}B VLT, {binFixups.Count} fixups."));

        diagnostics = diagList;
        return new ManifestArtifacts
        {
            PackageSlug = packageSlug,
            MapSpecs = specs,
            BinFile = binBytes,
            VltFile = vltBytes,
        };
    }

    // Per-map BinPool offset book-keeping (mirrors MinimalDlcBuilder.MapBinData,
    // scoped to this builder's layout pass).
    private sealed class MapBinSlots
    {
        public required DlcSpec Spec;
        public uint WorldNamePtr;
        public uint WorldHalPtr;
        public uint LocHalPtr;
        public uint LocDescPtr;
        public uint WorldStreamPtr;
        public uint WorldBigPtr;
        public uint ShortNamePtr;
        public uint SpawnPtr;
        public uint SkyBoxModelPtr;
        public uint SkyBoxTexturePtr;
        public uint WorldRef16Off;
        public uint FeLayoutOffset;
        public uint FeMapInfoOff;
        public uint FeMapTextureKeyPtr;
        public uint AudioDataOff;
        public uint DmoBanksOff;
        public uint FeMapIconOffsetOff;
        public uint WorldMapCategoryRef24;
        public uint FeMapCategoryRef24;
        // aud + worldpainter + progression_summary_group slots
        public uint EmitterFilesArrayOff;
        public uint NisSpeechRefOff;
        public uint WpLayoutOff;
        public uint PsgChallengeGroupArrayOff;
        public uint PsgIconRef16Off;
        public uint PsgTitlePtr;
    }

    private static string BuildOfflineFilterLua(IReadOnlyList<DlcSpec> specs)
    {
        // Byte-for-byte mirror of MinimalDlcBuilder/Arena.Dlc.cs:55-66.
        // Header line uses ` ) then` (space before `then`, no `and item.Unlocked`).
        // Earlier audit pass mis-introduced `and item.Unlocked` here; that syntax
        // matches the freeskate filter, not the offline fe_locations filter.
        var sb = new System.Text.StringBuilder();
        sb.AppendLine("do");
        sb.AppendLine("    if( item.ClassKey == Attrib.ClassName.fe_locations ) then");
        // One IsLocationInWorld test per physical DIST (WorldKey); locators of
        // the same DIST share one world.
        foreach (var worldKey in specs.Select(s => s.WorldKey).Distinct(StringComparer.Ordinal))
        {
            sb.AppendLine($"        if( LocationFilterHelpers.IsLocationInWorld( item, \"{worldKey}\" ) ) then");
            sb.AppendLine("            return true;");
            sb.AppendLine("        end");
        }
        sb.AppendLine("    end");
        sb.AppendLine("    return false;");
        sb.Append("end;");
        return sb.ToString();
    }

    private static string BuildOnlineFilterLua(IReadOnlyList<DlcSpec> specs)
    {
        // Combined online freeskate filter: covers every world in the package
        // via OR'd IsLocationInWorld(item, <dist>). IsSkatePark guard + ChallengeType
        // check match retail per-world filter shape (verified at
        // retail dlc_danny_way_park.bin offset 0x2A4).
        var sb = new System.Text.StringBuilder();
        sb.AppendLine("do");
        sb.AppendLine("\tif( item.ClassKey == Attrib.ClassName.challenges )then");
        sb.AppendLine("\t\tif( item.GlobalData.ChallengeType == Challenge.eChallengeTypes.OnlineFreeSkate )then");
        sb.Append("\t\t\tif( item.GlobalData.World.IsSkatePark == false and (");
        // OR over each distinct world (WorldKey), not per-locator
        var onlineWorlds = specs.Select(s => s.WorldKey).Distinct(StringComparer.Ordinal).ToList();
        for (int i = 0; i < onlineWorlds.Count; i++)
        {
            if (i == 0) sb.AppendLine();
            sb.Append($"\t\t\t\tLocationFilterHelpers.IsLocationInWorld( item, \"{onlineWorlds[i]}\" )");
            if (i + 1 < onlineWorlds.Count) sb.AppendLine(" or"); else sb.AppendLine();
        }
        sb.AppendLine("\t\t\t) )then");
        sb.AppendLine("\t\t\t\treturn true;");
        sb.AppendLine("\t\t\tend");
        sb.AppendLine("\t\tend");
        sb.AppendLine("\tend");
        sb.AppendLine("\t");
        sb.AppendLine("\treturn false;");
        sb.Append("end;");
        return sb.ToString();
    }

    private static string BuildMapSectionDisplayHalId(string packageSlug, string sectionSlug) =>
        "ID_MAP_SECTION_" + DlcSpec.ToSlug(packageSlug).ToUpperInvariant() + "_" + sectionSlug.ToUpperInvariant();
}
