using System.Collections.Generic;
using System.Globalization;
using System.IO;

namespace Arena.Read;

// indexes standalone texture PSG files under a DIST folder. runtime packages
// store them as {GUID:016X}.psg under cPres_* / cTex_* / cPres_Global (BlenRose export layout).
public static class PsgDistTextureIndex
{
    // maps texture GUID (from material channels / TOC) to the first matching
    // file path. later paths overwrite earlier ones, last wins (tile-local overrides).
    public static Dictionary<ulong, string> Scan(string distFolder)
    {
        var map = new Dictionary<ulong, string>();
        if (string.IsNullOrEmpty(distFolder) || !Directory.Exists(distFolder))
            return map;

        foreach (string path in Directory.EnumerateFiles(distFolder, "*.psg", SearchOption.AllDirectories))
        {
            string stem = Path.GetFileNameWithoutExtension(path);
            if (stem.Length < 16) continue;
            if (!ulong.TryParse(stem, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out ulong g))
                continue;
            map[g] = path;
        }

        return map;
    }
}
