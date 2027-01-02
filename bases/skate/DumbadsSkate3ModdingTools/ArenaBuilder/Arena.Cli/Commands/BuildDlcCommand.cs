using Arena.Dlc;
using Arena.Dlc.Inputs;
using Arena.Dlc.Modules.Orchestrator;
using Arena.Dlc.Outputs;

namespace Arena.Cli.Commands;

/// <summary>
/// `build dlc` — minimal DLC driver mirroring MinimalDlcBuilder.exe's argument shape so the same
/// <c>--dist</c>/<c>--package</c>/<c>--prefix</c>/<c>--out</c> invocation produces a Arena.Dlc.Core-built
/// tree for output diffing. Was the standalone <c>DlcBuilderCli</c>.
/// </summary>
internal static class BuildDlcCommand
{
    public static int Run(string[] args)
    {
        try
        {
            var opts = ParseArgs(args);
            var package = new PackageInput
            {
                PackageName = opts.PackageName,
                Prefix = opts.Prefix,
                Maps = opts.Dists.Select(d => new MapInput
                {
                    DistFolderPath = d.Path,
                    // MinimalDlcBuilder defaults display name to the post-`DIST_` suffix of the folder,
                    // NOT the full folder name. Matching that here so language-pack strings byte-match.
                    DisplayName = d.Display ?? StripDistPrefix(Path.GetFileName(
                        d.Path.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar))),
                    DescriptionOverride = d.Desc,
                    Section = d.Section,
                    // SlugSuffix "_" slugs to "" so the world slug equals the base DIST-derived slug
                    // (byte-for-byte parity with MinimalDlcBuilder) while still passing the validator.
                    SlugSuffix = "_",
                    SpawnX = opts.SpawnX,
                    SpawnY = opts.SpawnY,
                    SpawnZ = opts.SpawnZ,
                    SpawnYaw = opts.SpawnYaw,
                }).ToList(),
            };

            var orchestrator = new DlcBuildOrchestrator();
            var buildOptions = new BuildOptions
            {
                Platform = opts.Platform,
                PackBig = opts.Pack,
                PackOtsPsf = opts.Pack,
            };
            BuildResult result = orchestrator.Build(package, opts.OutputDirectory, buildOptions);

            foreach (Diagnostic d in result.Diagnostics)
                Console.WriteLine($"[{d.Level}] {d.Source}: {d.Message}");
            Console.WriteLine($"Status:  {result.Status}");
            Console.WriteLine($"Files:   {result.WrittenFiles.Count}");
            Console.WriteLine($"Elapsed: {result.Elapsed.TotalSeconds:F2}s");
            return result.Status == BuildStatus.Failed ? 1 : 0;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine("ERROR: " + ex.Message);
            return 1;
        }
    }

    private sealed record DistOpt(string Path, string? Display, string? Desc, string? Section);

    private sealed record CliOpts(
        IReadOnlyList<DistOpt> Dists,
        string OutputDirectory,
        string PackageName,
        string Prefix,
        DlcPlatform Platform,
        bool Pack,
        float SpawnX,
        float SpawnY,
        float SpawnZ,
        float SpawnYaw);

    private static CliOpts ParseArgs(string[] args)
    {
        var dists = new List<DistOpt>();
        string? outDir = null;
        string? packageOverride = null;
        string prefix = "dlc";
        var platform = DlcPlatform.Ps3;
        bool pack = false;
        float spawnX = 1f;
        float spawnY = 0f;
        float spawnZ = 0f;
        float spawnYaw = 0f;

        for (int i = 0; i < args.Length; i++)
        {
            switch (args[i])
            {
                case "--dist":
                    dists.Add(new DistOpt(Require(args, ref i, "--dist"), null, null, null));
                    break;
                case "--display":
                    if (dists.Count == 0) throw new InvalidOperationException("--display must follow --dist.");
                    dists[^1] = dists[^1] with { Display = Require(args, ref i, "--display") };
                    break;
                case "--desc":
                    if (dists.Count == 0) throw new InvalidOperationException("--desc must follow --dist.");
                    dists[^1] = dists[^1] with { Desc = Require(args, ref i, "--desc") };
                    break;
                case "--section":
                    if (dists.Count == 0) throw new InvalidOperationException("--section must follow --dist.");
                    dists[^1] = dists[^1] with { Section = Require(args, ref i, "--section") };
                    break;
                case "--out":
                    outDir = Require(args, ref i, "--out");
                    break;
                case "--prefix":
                    prefix = Require(args, ref i, "--prefix");
                    break;
                case "--package":
                    packageOverride = Require(args, ref i, "--package");
                    break;
                case "--platform":
                    platform = Require(args, ref i, "--platform").ToLowerInvariant() switch
                    {
                        "xbox" or "xbox360" or "x360" or "x" => DlcPlatform.Xbox360,
                        "ps3" or "p"                          => DlcPlatform.Ps3,
                        var other => throw new InvalidOperationException(
                            $"--platform must be 'ps3' or 'xbox' (got '{other}')."),
                    };
                    break;
                case "--pack":
                    pack = true;
                    break;
                case "--spawn":
                    ParseSpawn(Require(args, ref i, "--spawn"), out spawnX, out spawnY, out spawnZ);
                    break;
                case "--yaw":
                    spawnYaw = ParseFloat(Require(args, ref i, "--yaw"), "--yaw");
                    break;
                default:
                    throw new InvalidOperationException("Unknown argument: " + args[i]);
            }
        }
        if (dists.Count == 0)
            throw new InvalidOperationException("Missing required argument: --dist <DIST folder path>");
        if (dists.Count > 1 && string.IsNullOrWhiteSpace(packageOverride))
            throw new InvalidOperationException("Multiple --dist paths require --package <name>.");
        outDir ??= Directory.GetCurrentDirectory();
        string pkgName = packageOverride
            ?? dists[0].Display
            ?? Path.GetFileName(dists[0].Path.TrimEnd(
                Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar));
        return new CliOpts(dists, outDir, pkgName, prefix, platform, pack,
            spawnX, spawnY, spawnZ, spawnYaw);
    }

    private static void ParseSpawn(string value, out float x, out float y, out float z)
    {
        string[] parts = value.Split(',', StringSplitOptions.TrimEntries);
        if (parts.Length != 3)
            throw new InvalidOperationException("--spawn must be formatted as x,y,z.");
        x = ParseFloat(parts[0], "--spawn x");
        y = ParseFloat(parts[1], "--spawn y");
        z = ParseFloat(parts[2], "--spawn z");
    }

    private static float ParseFloat(string value, string flag)
    {
        if (!float.TryParse(value, System.Globalization.NumberStyles.Float,
                System.Globalization.CultureInfo.InvariantCulture, out float result))
            throw new InvalidOperationException($"{flag} must be a number (got '{value}').");
        return result;
    }

    private static string Require(string[] args, ref int i, string flag)
    {
        if (i + 1 >= args.Length) throw new InvalidOperationException("Missing value after " + flag);
        return args[++i];
    }

    private static string StripDistPrefix(string folderName) =>
        folderName.StartsWith("DIST_", StringComparison.OrdinalIgnoreCase)
            ? folderName["DIST_".Length..]
            : folderName;
}
