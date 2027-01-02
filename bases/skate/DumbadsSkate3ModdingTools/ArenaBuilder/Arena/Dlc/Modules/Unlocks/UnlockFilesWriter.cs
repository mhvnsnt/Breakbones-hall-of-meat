using System.Text;
using Arena.Dlc.Modules.DlcManifest;
using Arena.Dlc.Modules.OtsPsg;
using Arena.Dlc.Modules.Race;

namespace Arena.Dlc.Modules.Unlocks;

// Writes the two `data/unlocks/*.unlock` entitlement files. Engine-side
// `DlcSlot_IsInstalledOrEntitled_GATE` checks against the DLC_PRODUCT
// registry when filtering content for the online lobby  -  so the product
// file (`DLC_PRODUCT,<id>`) is mandatory.
//
// The main `<slug>.unlock` file holds only true ENTITLEMENTS (e.g.
// `CLOTHING_UNLOCK,...`). It MUST NOT list challenges. Verified against the
// shipped Danny Way DLC: `dwaypark.unlock` contains a single
// `CLOTHING_UNLOCK,...` line  -  NO `CHALLENGES,`, `WORLDS,`, or
// `SKATEPARK_SET,` entries. Listing `CHALLENGES,<key>` here entitles each
// challenge as already-owned, which surfaces it in the in-game challenge
// menu BEFORE the player has discovered it in-world (the symptom). Stock /
// DanWay challenges are discovered through play and entitled via that
// discovery, not via this file. We currently have no clothing/gear
// entitlements to emit, so the main file is empty; add real unlock lines
// here if/when the package ships unlockable assets.
//
// Both files are ASCII with LF line endings (no BOM).
public static class UnlockFilesWriter
{
    public static void Write(
        string packageSlug,
        IReadOnlyList<DlcSpec> mapSpecs,
        IReadOnlyList<OtsChallengeSpec> otsChallenges,
        IReadOnlyList<RaceChallengeSpec> raceChallenges,
        string stagingDataDir,
        IList<string> writtenFiles)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(packageSlug);
        ArgumentNullException.ThrowIfNull(mapSpecs);
        ArgumentNullException.ThrowIfNull(otsChallenges);
        ArgumentNullException.ThrowIfNull(raceChallenges);
        ArgumentException.ThrowIfNullOrWhiteSpace(stagingDataDir);
        ArgumentNullException.ThrowIfNull(writtenFiles);

        string unlocksDir = Path.Combine(stagingDataDir, "unlocks");
        Directory.CreateDirectory(unlocksDir);

        string slugLc = packageSlug.ToLowerInvariant();

        // Main unlock  -  true entitlements only (clothing/gear packs etc.).
        // Deliberately NO WORLDS / CHALLENGES / SKATEPARK_SET lines: those
        // entitle challenges as already-owned and force them into the in-game
        // challenge menu before the player discovers them in-world. The shipped
        // Danny Way DLC's main unlock carries only a CLOTHING_UNLOCK line.
        // We have no unlockable assets yet, so this file is empty. (mapSpecs /
        // otsChallenges / raceChallenges are retained on the signature for when
        // real per-content entitlements are added.)
        var lines = new List<string>();

        string mainUnlockPath = Path.Combine(unlocksDir, slugLc + ".unlock");
        File.WriteAllText(mainUnlockPath,
            lines.Count > 0 ? string.Join("\n", lines) + "\n" : string.Empty,
            Encoding.ASCII);
        writtenFiles.Add(mainUnlockPath);

        // Product unlock  -  registers DLC_PRODUCT in the entitlement registry.
        // The 16-char product id MUST match dlc_mapping.product_id and the
        // DLC's install folder name. Engine cross-references all three.
        string productSlugUpper = packageSlug.ToUpperInvariant();
        string productId = (productSlugUpper + "0000000000000000").Substring(0, 16);
        string productUnlockPath = Path.Combine(unlocksDir, slugLc + "0000_product00000000.unlock");
        File.WriteAllText(productUnlockPath, "DLC_PRODUCT," + productId + "\n", Encoding.ASCII);
        writtenFiles.Add(productUnlockPath);
    }
}
