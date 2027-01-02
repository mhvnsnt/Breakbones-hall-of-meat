using System.Globalization;
using System.Numerics;
using Arena.Scene;

namespace Arena.Cli.Commands;

/// <summary>
/// `build dmo` — wraps a prebuilt world DIST (the tile cPres_*/cSim_* set incl. any dmo_banks/DMO_&lt;name&gt;)
/// into a deployable raw Xbox360 <c>&lt;slug&gt;_00000000.big</c> with a freeskate locator. Was the standalone
/// <c>DmoDlcCli</c>; now a thin arg-parser over the shared <see cref="DmoDlcExporter"/>.
/// </summary>
internal static class BuildDmoCommand
{
    public static int Run(string[] args)
    {
        var distFolder = Arg(args, "--dist");
        var outDir = Arg(args, "--out");
        var name = Arg(args, "--name");
        if (distFolder == null || outDir == null || name == null)
        {
            Console.Error.WriteLine("usage: build dmo --dist <DIST folder> --out <dir> --name <pkg> " +
                                    "[--spawn x,y,z] [--locator <name>] [--category Maps]");
            return 2;
        }
        if (!Directory.Exists(distFolder))
        {
            Console.Error.WriteLine($"DIST folder not found: {distFolder}");
            return 2;
        }
        distFolder = Path.GetFullPath(distFolder);
        Directory.CreateDirectory(outDir);

        Vector3 spawn = Vector3.Zero;
        var spawnArg = Arg(args, "--spawn");
        if (spawnArg != null)
        {
            var p = spawnArg.Split(',');
            if (p.Length == 3 &&
                float.TryParse(p[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var x) &&
                float.TryParse(p[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var y) &&
                float.TryParse(p[2], NumberStyles.Float, CultureInfo.InvariantCulture, out var z))
                spawn = new Vector3(x, y, z);
        }

        var result = DmoDlcExporter.Export(distFolder, outDir, name, spawn,
            Arg(args, "--locator"), Arg(args, "--category") ?? "Maps", Console.WriteLine);
        return result.Ok ? 0 : 1;
    }

    private static string? Arg(string[] a, string key)
    {
        int i = Array.IndexOf(a, key);
        return i >= 0 && i + 1 < a.Length ? a[i + 1] : null;
    }
}
