using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace Arena.Dlc.Modules.Dmo;

// One loose DMO model rx2 found in a DIST's dmo/ folder, produced by ArenaBuilder
// (TileBuildPipeline, DmoLooseModel=on). Filename: <name>__<category>__<AssetID16hex>.rx2.
//
// AssetID = rx2 filename GUID (== m_uiGuidInstance == dmo_models layout key). ModelId
// = distinct dropper model guid (T03) baked into the rx2's identity chain by ArenaBuilder;
// it's what fe_park_demo_models.modelID must equal (not the AssetID; stock keeps them
// distinct). Category = fe_park_categories key (dmo_boxes/dmo_barriers/...), picks both the
// delivery folder (content/dynamic/model/dynamic/<category>/) and the dropper UI grouping.
public sealed record DmoLooseAsset(string Name, string Category, ulong AssetId, ulong ModelId, string SourcePath)
{
    // dmo_models row key  -  stock convention e.g. "basketball_dmo".
    public string DmoModelKey => Name.EndsWith("_dmo", StringComparison.OrdinalIgnoreCase) ? Name : Name + "_dmo";

    // fe_park_demo_models row key  -  stock convention e.g. "dmo_glbl_pylonpole".
    public string DemoModelKey => "dmo_glbl_" + Name;

    // Bare-hex delivery filename the engine keys on: "0x<AssetID>.rx2".
    public string DeliveryFileName => $"0x{AssetId:x16}.rx2";
}

public static class DmoLooseScanner
{
    // Loose-DMO subfolder inside a DIST (mirror of TileBuildOptions.DmoLooseFolder).
    public const string DmoLooseFolder = "dmo";

    // Enumerate loose DMO rx2 in <distFolderPath>/dmo/. Empty if folder absent (DIST
    // with no DMOs). Filenames that don't parse are skipped.
    public static IReadOnlyList<DmoLooseAsset> Scan(string distFolderPath)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(distFolderPath);
        string dir = Path.Combine(distFolderPath.Trim().Trim('"'), DmoLooseFolder);
        if (!Directory.Exists(dir)) return Array.Empty<DmoLooseAsset>();

        var list = new List<DmoLooseAsset>();
        foreach (string path in Directory.EnumerateFiles(dir, "*.rx2", SearchOption.TopDirectoryOnly))
        {
            if (TryParse(path, out var asset)) list.Add(asset);
        }
        return list;
    }

    // Parse "<name>__<category>__<AssetID>.rx2". Also tolerates the bare-hex
    // legacy form "<AssetID>.rx2" (name/category defaulted).
    public static bool TryParse(string path, out DmoLooseAsset asset)
    {
        asset = null!;
        string stem = Path.GetFileNameWithoutExtension(path);
        string[] parts = stem.Split("__", StringSplitOptions.None);

        string name, category, hex;
        if (parts.Length >= 3)
        {
            name = parts[0];
            category = parts[1];
            hex = parts[^1];
        }
        else if (parts.Length == 1)
        {
            // Bare-hex legacy: derive a name, default category.
            hex = parts[0];
            name = "dmo_" + hex;
            category = "dmo_boxes";
        }
        else
        {
            return false;
        }

        // AssetID: strip optional 0x, parse 16-hex.
        if (hex.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) hex = hex.Substring(2);
        if (!ulong.TryParse(hex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong assetId))
            return false;
        if (string.IsNullOrWhiteSpace(name) || string.IsNullOrWhiteSpace(category))
            return false;

        ulong modelId = ParseModelId(path, assetId);
        asset = new DmoLooseAsset(name, category, assetId, modelId, path);
        return true;
    }

    // DMO identity chain ArenaBuilder bakes into the rx2 as ASCII:
    //   "<xx>_DMO_GLBL_<Name>_0x<A>:0x<B>:0x<T03>:0x<T07>::0x<T07>"
    // T03 (dropper model guid = fe_park_demo_models.modelID) is the guid right before the
    // "::0x<T07>" tail. Anchor on "::" so we don't confuse it with A/B. Falls back to the
    // filename AssetID if the chain is absent (legacy rx2).
    private static readonly Regex ChainRe = new(
        @":0x([0-9a-fA-F]{16}):0x([0-9a-fA-F]{16})::0x([0-9a-fA-F]{16})",
        RegexOptions.Compiled);

    private static ulong ParseModelId(string path, ulong assetIdFallback)
    {
        try
        {
            byte[] bytes = File.ReadAllBytes(path);
            // The chain is 7-bit ASCII; Latin1 gives a byte-faithful string to regex over.
            string text = Encoding.Latin1.GetString(bytes);
            Match m = ChainRe.Match(text);
            if (m.Success &&
                ulong.TryParse(m.Groups[1].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong t03))
                return t03;
        }
        catch (IOException) { }
        return assetIdFallback;
    }
}
