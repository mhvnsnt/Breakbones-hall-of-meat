using System.Numerics;
using Arena.Dlc;
using Arena.Dlc.Outputs;

namespace Arena.Scene;

//
// Wraps a packed world DIST into a deployable Xbox360 <slug>_00000000.big with a single
// freeskate locator  -  the same "export DLC" step the CLI (build dmo / build world --big)
// and the WinForms host share. Reusable so there is exactly one code path from DIST to deployable .big.
//
public static class DmoDlcExporter
{
    public sealed record Result(bool Ok, string? BigPath, BuildResult Build);

    // distRoot: A packed DIST folder (cPres_*/cSim_* streams, incl. any dmo_banks/DMO_<name>).
    // outDir: Where the deployable Content tree + surfaced .big are written.
    // name: Package / world name.
    // spawn: Freeskate spawn position.
    // locatorName: Freeskate locator (FE map entry) name; defaults to name if blank.
    // category: FE category bucket (e.g. "Maps").
    public static Result Export(string distRoot, string outDir, string name, Vector3 spawn,
        string? locatorName, string category, Action<string> log)
    {
        locatorName = string.IsNullOrWhiteSpace(locatorName) ? name : locatorName;

        log($"[dlc] wrapping DIST -> .big: freeskate locator '{locatorName}' @ ({spawn.X},{spawn.Y},{spawn.Z}) category='{category}'");
        var scene = new EditorScene { PackageName = name };
        Dist dist = scene.CreateDist(name, Path.GetFullPath(distRoot));
        scene.ActiveMapId = dist.Id;
        dist.Locators.Add(new Locator
        {
            Name = locatorName,
            Category = category,
            Position = spawn,
            Kind = LocatorKind.FreeskateAnchor,
            Owner = OwnerKind.Freeskate,
        });

        var pkg = SceneToPackageInput.Convert(scene, packageNameOverride: name);
        IDlcBuilder builder = DlcBuilders.CreateDefault();
        var opts = new BuildOptions { Platform = DlcPlatform.Xbox360, PackBig = true, PackOtsPsf = true };

        // Build into a throwaway staging dir. The DlcBuilder orchestrator emits a nested content-manager
        // tree (0000…/<titleId>/…/<slug>_00000000.big)  -  but skate3Renderer mounts the FLAT layout
        // dlc/<Name>/<slug>_00000000.big (exactly like the stock Asian/BADLands DLCs). Staging keeps that
        // nested tree out of the deploy folder so we surface only the flat .big the game actually reads.
        string outFull = Path.GetFullPath(outDir);
        string stageDir = Path.Combine(outFull, "_dlcstage_" + name);
        try { if (Directory.Exists(stageDir)) Directory.Delete(stageDir, true); } catch { }
        Directory.CreateDirectory(stageDir);
        BuildResult result = builder.Build(pkg, stageDir, opts);

        foreach (var d in result.Diagnostics)
            log($"  [{d.Level}] {d.Source}: {d.Message}");
        log($"[dlc] status={result.Status} elapsed={result.Elapsed}");
        if (result.HasErrors)
        {
            TryDelete(stageDir);
            return new Result(false, null, result);
        }

        string? big = result.WrittenFiles.FirstOrDefault(f => f.EndsWith(".big", StringComparison.OrdinalIgnoreCase));
        if (big != null && File.Exists(big))
        {
            // Deployable DLC folder = <outDir>/<Name>/<slug>_00000000.big. If outDir already IS the named
            // DLC folder (…/dlc/<Name>), write straight into it; otherwise nest under <Name>. Either way the
            // result is the flat layout the game mounts  -  copy the <Name> folder into
            // skate3Renderer_Portable/dlc/ (or point --out at dlc/ to land it there directly).
            string outLeaf = Path.GetFileName(Path.TrimEndingDirectorySeparator(outFull));
            string deployDir = string.Equals(outLeaf, name, StringComparison.OrdinalIgnoreCase)
                ? outFull
                : Path.Combine(outFull, name);
            Directory.CreateDirectory(deployDir);
            string deployBig = Path.Combine(deployDir, Path.GetFileName(big));
            File.Copy(big, deployBig, overwrite: true);
            TryDelete(stageDir);
            log($"[dlc] DEPLOYABLE DLC: {deployDir}  (flat <slug>_00000000.big — copy this folder into skate3Renderer_Portable/dlc/)");
            return new Result(true, deployBig, result);
        }

        TryDelete(stageDir);
        log("[dlc] no .big in WrittenFiles — check diagnostics.");
        return new Result(true, null, result);
    }

    private static void TryDelete(string dir)
    {
        try { if (Directory.Exists(dir)) Directory.Delete(dir, true); } catch { }
    }
}
