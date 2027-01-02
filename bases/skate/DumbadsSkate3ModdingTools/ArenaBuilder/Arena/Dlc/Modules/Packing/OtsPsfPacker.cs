using System.Diagnostics;

namespace Arena.Dlc.Modules.Packing;

// Wraps EA's `Stream File Tool.exe` to pack each per-OTS-challenge
// `cSim_Global` folder into `cSim_Global.psf` next to the manifest stubs.
//
// The engine streams `cSim_Global.psf` (NOT the unpacked folder) when the
// challenge's mission folder loads. Without packing the asset stream system
// gets a NULL pointer for the trigger volume PSG and crashes inside the
// arena fixup chain.
//
// CLI: `Stream File Tool.exe pack --folder=<missionFolder> --type=sim --platform=p`
// where `<missionFolder>` is the parent containing the cSim_Global subfolder.
//
// The tool can exit non-zero even on success (it's a GUI app repurposed as a
// CLI), so we use the existence of `cSim_Global.psf` as the success signal
// rather than the exit code.
public static class OtsPsfPacker
{
    public const string StreamToolExeName = "Stream File Tool.exe";

    public sealed record PackResult(int Packed, int Failed, IReadOnlyList<string> Diagnostics);

    // For every mission folder under `missionsRoot` that contains a `cSim_Global` subfolder, pack it into
    // `cSim_Global.xsf` NATIVELY via Arena.StreamFilePacker  -  no Stream File Tool.exe
    // (which crashed past ~5 members). On success the source folder is removed (retail layout: only the .xsf).
    // X360 (.xsf) only; the active pipeline is Xbox 360. (streamToolPlatform kept for the
    // call-site; PS3 .psf is a different container and not produced natively.)
    public static PackResult PackAll(string missionsRoot, string streamToolPlatform = "p")
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(missionsRoot);
        var diags = new List<string>();
        if (!Directory.Exists(missionsRoot))
        {
            diags.Add($"missions root not found: {missionsRoot}");
            return new PackResult(0, 0, diags);
        }
        diags.Add("packing OTS mission cSim natively (StreamFilePacker, comp=0) — no Stream File Tool.exe.");

        int packed = 0, failed = 0;
        foreach (string missionDir in Directory.EnumerateDirectories(missionsRoot))
        {
            string cSimDir = Path.Combine(missionDir, "cSim_Global");
            if (!Directory.Exists(cSimDir)) continue;

            string missionName = Path.GetFileName(missionDir);
            try
            {
                // Packs the cSim_Global folder -> <missionDir>/cSim_Global.xsf + <missionName>_Sim.* companions.
                Arena.StreamFilePacker.PackType(missionDir, "Sim", "cSim_", diags.Add);
            }
            catch (Exception ex)
            {
                diags.Add($"native pack failed for '{missionName}': {ex.Message}");
                failed++;
                continue;
            }

            string xsfPath = Path.Combine(missionDir, "cSim_Global.xsf");
            if (!File.Exists(xsfPath))
            {
                diags.Add($"FAILED to produce {xsfPath} for '{missionName}'. Engine WILL crash on load.");
                failed++;
                continue;
            }

            // Source folder contributed its content; remove to match retail layout.
            try { Directory.Delete(cSimDir, recursive: true); }
            catch (Exception ex) { diags.Add($"warning: cleanup failed for {cSimDir}: {ex.Message}"); }

            packed++;
        }

        return new PackResult(packed, failed, diags);
    }
}
