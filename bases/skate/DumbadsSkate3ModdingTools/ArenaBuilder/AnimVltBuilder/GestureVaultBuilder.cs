using System.Text;
using DlcBuilder.Builders;
using DlcBuilder.Modules.DlcManifest.Vlt;

namespace AnimVltBuilder;

/// Builds the most minimal Skate 3 animation DLC possible: a single
/// <c>cac_body</c>-class vault (<c>.vlt</c> + <c>.bin</c> + <c>.vaultlist.xml</c>)
/// that references one or more standalone RAW gesture <c>.abin</c> clips by name,
/// plus the clip files themselves staged under <c>data/anim/gesture/</c>.
///
/// Anchored to byte-verified stock data (skatercollections.bin @0x6F380, the
/// <c>wave</c> row) + IDA traces of the X360 Skate 2 binary
/// (<c>Character::CASAnimationLibrary::LoadGesture</c>,
/// <c>cVaultManager::StartDLCLoad("dlcbig:data\db\")</c>):
///
///   • A gesture = one <c>cac_body</c> row, LAYOUT storage (0 attributes). The
///     46-byte layout blob lives in the sibling <c>.bin</c>; the row header's
///     <c>layout_offset</c> points at it (PtrN-patched by the VLT writer).
///   • <c>body_animation</c> (EA::Reflection::Text, char*) sits at layout+0x20,
///     is ZERO on disk, and is PtrN-fixed to the <c>"cac_male_&lt;name&gt;"</c> string
///     in the <c>.bin</c>. Engine path = <c>"data/anim/gesture/" + body_animation + ".abin"</c>.
///   • Every stock gesture ships identical body_pos/rot/rot_speed (CAC preview
///     turntable framing) — we clone the exact <c>wave</c> bytes.
///   • Parent = <c>standing</c> (a stock <c>cac_body</c> row → same-class parent).
///
/// The vault + bin + abin are all big-endian and platform-identical, so ONE
/// staging tree packs for both PS3 and Xbox 360 (only <c>BigFilePacker</c>'s
/// packaging step differs).
public static class GestureVaultBuilder
{
    /// The stock <c>cac_body</c> layout struct (46 bytes), byte-for-byte from the
    /// retail <c>wave</c> row. Identical for every gesture; only the +0x20
    /// <c>body_animation</c> pointer (zero here) + its target string differ.
    ///   +0x00 body_rot_axis  Vector3   (0, 1, 0) + pad   = 00000000 3F800000 00000000 00000000
    ///   +0x10 body_pos       Vector3   (-1, 0, -7.05)+pad = BF800000 00000000 C0E1999A 00000000
    ///   +0x20 body_animation char*     = 00000000 (PtrN-patched at runtime)
    ///   +0x24 body_rot_speed float     0.1  = 3DCCCCCD
    ///   +0x28 body_rot       float     260  = 43820000
    ///   +0x2C body_gesture   bool      01
    ///   +0x2D body_debug     bool      00
    private static readonly byte[] CacBodyLayoutTemplate = Convert.FromHexString(
        "000000003F8000000000000000000000" +
        "BF80000000000000C0E1999A00000000" +
        "000000003DCCCCCD438200000100");

    /// The stock <c>standing</c> cac_body row layout (46 bytes, from
    /// skatercollections standing.xml @0x6F020). Same as the gesture template but
    /// <c>body_gesture=00</c> (it's the idle pose, not a gesture) and
    /// <c>body_animation="CAS_Stand"</c>. We ship this row IN the DLC vault so a
    /// gesture row's Parent="standing" resolves in-vault (a cross-vault parent to
    /// the base game's "standing" does NOT resolve at DLC-init -> mParent=NULL ->
    /// the CAC preview char vanishes; same class of bug the race framework rows fix).
    private static readonly byte[] StandingLayoutTemplate = Convert.FromHexString(
        "000000003F8000000000000000000000" +
        "BF80000000000000C0E1999A00000000" +
        "000000003DCCCCCD438200000000");

    /// Byte offset of the <c>body_animation</c> char* slot inside the layout blob.
    private const uint BodyAnimationSlotOffset = 0x20;

    /// The male gesture-file prefix the engine's female-name derivation keys on
    /// (Character::CASAnimationLibrary::LoadGesture erases these 9 chars and
    /// prepends "cac_female_" for female skaters).
    private const string MalePrefix = "cac_male_";
    private const string FemalePrefix = "cac_female_";

    public sealed record GestureInput(string Key, string BodyAnimation, string MaleAbinPath, string? FemaleAbinPath, string? DisplayName = null);

    /// The FE localization HALID for a gesture's picker name. The vault .bin bakes
    /// this string; the DLC's LANGUAGE_English bin maps it (DJB2-hashed) to the
    /// display text, and the recomp points the CAC picker item-text at it so the FE
    /// LocalizerManager resolves it -- same path stock gesture names use
    /// ("ID_GESTURE_..."). Sanitized to [A-Z0-9_] so it's a valid HALID.
    public static string GestureHalId(string key)
    {
        var sb = new StringBuilder("ID_GESTURE_");
        foreach (char c in key.ToUpperInvariant())
            sb.Append(char.IsLetterOrDigit(c) ? c : '_');
        return sb.ToString();
    }

    /// Per-gesture .bin offsets the recomp needs to show a real picker name:
    ///   LayoutOffset = file offset of this gesture's cac_body layout blob. At
    ///     runtime the engine resolves it to vaultBase+LayoutOffset (mLayoutPtr), so
    ///     the recomp recovers vaultBase = mLayoutPtr - LayoutOffset.
    ///   NameOffset   = file offset of the display-name ASCII string in the same
    ///     .bin (0 if no DisplayName). Picker name pointer = vaultBase + NameOffset.
    public sealed record GestureOffsets(string Key, uint LayoutOffset, uint NameOffset);

    public sealed record BuildResult(
        bool Success,
        string StagingRoot,
        string VltPath,
        string BinPath,
        string VaultListPath,
        IReadOnlyList<string> StagedAbins,
        IReadOnlyList<GestureInput> Gestures,
        IReadOnlyList<GestureOffsets> Offsets,
        IReadOnlyList<string> Diagnostics);

    /// Resolve a list of input <c>.abin</c> file paths into gesture descriptors
    /// using the <c>cac_male_&lt;name&gt;.abin</c> filename convention:
    ///   key            = the part after "cac_male_"  (e.g. "myemote")
    ///   body_animation = the full stem              (e.g. "cac_male_myemote")
    /// A sibling <c>cac_female_&lt;name&gt;.abin</c> is auto-paired if present.
    /// Files not following the convention are still accepted (key = full stem,
    /// body_animation = full stem) with a warning — the engine's female
    /// derivation just won't apply.
    public static IReadOnlyList<GestureInput> ResolveGestures(
        IEnumerable<string> abinPaths, IList<string> diagnostics)
    {
        ArgumentNullException.ThrowIfNull(abinPaths);
        ArgumentNullException.ThrowIfNull(diagnostics);

        var gestures = new List<GestureInput>();
        foreach (string raw in abinPaths)
        {
            string path = raw.Trim().Trim('"');
            if (!File.Exists(path))
            {
                diagnostics.Add($"ERROR: abin not found: {path}");
                continue;
            }

            string stem = Path.GetFileNameWithoutExtension(path);

            // Skip female files handed in directly — they're paired to their male.
            if (stem.StartsWith(FemalePrefix, StringComparison.OrdinalIgnoreCase))
            {
                diagnostics.Add($"note: '{stem}' looks like a female clip; it is auto-paired to its male counterpart, not authored as its own row. Skipping as a primary input.");
                continue;
            }

            string key;
            string bodyAnimation = stem;
            if (stem.StartsWith(MalePrefix, StringComparison.OrdinalIgnoreCase))
            {
                key = stem[MalePrefix.Length..];
                if (key.Length == 0)
                {
                    diagnostics.Add($"ERROR: '{stem}' has an empty gesture name after '{MalePrefix}'. Skipping.");
                    continue;
                }
            }
            else
            {
                key = stem;
                diagnostics.Add($"warning: '{stem}' does not follow the '{MalePrefix}<name>.abin' convention; using key='{stem}', body_animation='{stem}'. Female skaters won't resolve a female variant.");
            }

            // Auto-pair a sibling female clip: cac_male_<name> -> cac_female_<name>.
            string? femalePath = null;
            if (bodyAnimation.StartsWith(MalePrefix, StringComparison.OrdinalIgnoreCase))
            {
                string femaleStem = FemalePrefix + bodyAnimation[MalePrefix.Length..];
                string candidate = Path.Combine(Path.GetDirectoryName(path) ?? ".", femaleStem + ".abin");
                if (File.Exists(candidate))
                {
                    femalePath = candidate;
                    diagnostics.Add($"paired female clip: {femaleStem}.abin");
                }
                else
                {
                    diagnostics.Add($"note: no female clip '{femaleStem}.abin' alongside; male-only (female skaters fall back / miss this gesture).");
                }
            }

            gestures.Add(new GestureInput(key, bodyAnimation, path, femalePath));
        }
        return gestures;
    }

    /// Build the minimal animation vault into <paramref name="stagingRoot"/>
    /// (which will contain the <c>data/</c> subtree). <paramref name="packageName"/>
    /// names the vault files (<c>&lt;packageName&gt;.vlt/.bin/.vaultlist.xml</c>).
    public static BuildResult Build(string stagingRoot, string packageName, IReadOnlyList<GestureInput> gestures)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(stagingRoot);
        ArgumentException.ThrowIfNullOrWhiteSpace(packageName);
        ArgumentNullException.ThrowIfNull(gestures);

        var diagnostics = new List<string>();
        var stagedAbins = new List<string>();

        string dbDir = Path.Combine(stagingRoot, "data", "db");
        string gestureDir = Path.Combine(stagingRoot, "data", "anim", "gesture");
        Directory.CreateDirectory(dbDir);
        Directory.CreateDirectory(gestureDir);

        var bin = new BinPoolBuilder();
        var rows = new List<CollectionBlob>();
        var binFixups = new List<(uint fixupOffset, uint ptrValue)>();
        var offsets = new List<GestureOffsets>();

        // Ship the parent "standing" row IN this DLC vault so each gesture row's
        // Parent="standing" resolves in-vault at DLC-init. A cross-vault parent to
        // the base game's "standing" does NOT resolve (Attrib::Class::GetCollection
        // is per-class and the DLC vault resolves its own rows first) -> mParent
        // NULL -> the CAC preview char vanishes. This mirrors the race/OTS framework
        // rows (LocalDataFrameworkVltBuilder) that must ship their parent chain.
        // standing's own Parent="default" (the per-class universal root).
        {
            // 16-align: the layout's body_pos/body_rot_axis are VMX Vector3s the
            // engine reads with lvx (ignores low 4 addr bits). A misaligned layout
            // -> garbage transform -> vanished CAC char. Stock keeps these aligned.
            uint standingLayoutOff = bin.AddAlignedBlob(StandingLayoutTemplate);
            uint casStandStrOff = bin.AddString("CAS_Stand");
            binFixups.Add((standingLayoutOff + BodyAnimationSlotOffset, casStandStrOff));
            rows.Add(VltCollectionBuilder.BuildBareCollection(
                className: "cac_body",
                key: "standing",
                parent: "default",
                layoutOffset: standingLayoutOff));
            diagnostics.Add("shipped in-vault parent row cac_body/standing (parent=default)");
        }

        foreach (GestureInput g in gestures)
        {
            // 1. Layout blob (46B, verbatim stock template) into the bin pool.
            //    16-aligned: read via lvx (VMX Vector3 body_pos/body_rot_axis); an
            //    unaligned layout makes lvx read a garbage transform and the 2nd+
            //    gesture's CAC preview char vanishes. See AddAlignedBlob.
            uint layoutOffset = bin.AddAlignedBlob(CacBodyLayoutTemplate);

            // 2. The "cac_male_<name>" clip-name string into the bin pool.
            uint stringOffset = bin.AddString(g.BodyAnimation);

            // 2b. The picker name HALID ("ID_GESTURE_<KEY>") into the SAME bin pool,
            //     so it's already in guest memory when the vault loads (no runtime
            //     heap alloc). The recomp points the CAC picker's item-text pointer
            //     at vaultBase+nameOffset; the FE LocalizerManager resolves the HALID
            //     via the DLC's LANGUAGE_English bin (mapping this HALID -> display
            //     text). nameOffset=0 => recomp falls back to a placeholder.
            uint nameOffset = bin.AddString(GestureHalId(g.Key));
            offsets.Add(new GestureOffsets(g.Key, layoutOffset, nameOffset));

            // 3. PtrN fixup: patch the layout's body_animation slot (bin-relative)
            //    to point at the clip-name string (bin-relative). Mirrors the
            //    shipping FE-layout pattern (VltBinHelpers.BuildFeLayout).
            binFixups.Add((layoutOffset + BodyAnimationSlotOffset, stringOffset));

            // 4. cac_body row: 0 attributes, layout storage, parent = "standing".
            //    "standing" is shipped IN this vault (above) so this parent resolves
            //    in-vault -> mParent non-NULL -> preview char renders. (A cross-vault
            //    parent to the base game's "standing" would leave mParent NULL and
            //    vanish the char; see the in-vault standing row above.)
            CollectionBlob row = VltCollectionBuilder.BuildBareCollection(
                className: "cac_body",
                key: g.Key,
                parent: "standing",
                layoutOffset: layoutOffset);
            rows.Add(row);

            // 5. Stage the clip file(s) under data/anim/gesture/ using the exact
            //    stem the engine will look up ("cac_male_<name>.abin").
            string maleDst = Path.Combine(gestureDir, g.BodyAnimation + ".abin");
            File.Copy(g.MaleAbinPath, maleDst, overwrite: true);
            stagedAbins.Add(maleDst);
            if (g.FemaleAbinPath is not null)
            {
                string femaleStem = FemalePrefix + g.BodyAnimation[MalePrefix.Length..];
                string femaleDst = Path.Combine(gestureDir, femaleStem + ".abin");
                File.Copy(g.FemaleAbinPath, femaleDst, overwrite: true);
                stagedAbins.Add(femaleDst);
            }

            diagnostics.Add($"gesture '{g.Key}' -> body_animation='{g.BodyAnimation}' (layout@0x{layoutOffset:X}, str@0x{stringOffset:X})");
        }

        // Assemble the .vlt + .bin. dependencyName MUST equal the on-disk .bin
        // filename so the vault's DepN chunk resolves its companion at load.
        string vltFileName = packageName + ".vlt";
        string binFileName = packageName + ".bin";
        byte[] vltBytes = VltFileWriter.BuildVltWithCollections(vltFileName, binFileName, rows, binFixups);
        byte[] binBytes = bin.BuildBinFile();

        string vltPath = Path.Combine(dbDir, vltFileName);
        string binPath = Path.Combine(dbDir, binFileName);
        File.WriteAllBytes(vltPath, vltBytes);
        File.WriteAllBytes(binPath, binBytes);

        // Minimal vaultlist manifest: the Sk3 DLC vault loader reads it to know
        // which .vlt files in this pack to load (one entry = our vault).
        string vaultListPath = Path.Combine(dbDir, packageName + ".vaultlist.xml");
        File.WriteAllText(vaultListPath, BuildVaultList(vltFileName), new UTF8Encoding(false));

        diagnostics.Add($"wrote {vltFileName} ({vltBytes.Length:N0} B), {binFileName} ({binBytes.Length:N0} B), {Path.GetFileName(vaultListPath)}");

        return new BuildResult(true, stagingRoot, vltPath, binPath, vaultListPath,
            stagedAbins, gestures, offsets, diagnostics);
    }

    private static string BuildVaultList(string vltFileName)
    {
        var sb = new StringBuilder();
        sb.AppendLine("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
        sb.AppendLine("<VaultList>");
        sb.AppendLine($"  <VaultFile>{vltFileName}</VaultFile>");
        sb.AppendLine("</VaultList>");
        return sb.ToString();
    }
}
