using Arena.Dlc.Modules.DlcManifest;
using Arena.Dlc.Modules.MissionTemplates;

namespace Arena.Dlc.Modules.Freeskate;

// Writes 12 placeholder asset stubs per map under
// <outputDirectory>/content/missions/freeskate_<slug>/. Without these the engine's
// mission asset loader fails when the freeskate location starts ("You do not
// currently have the location needed to perform this action").
//
// Confirmed via Danny Way DLC: the only freeskate-shaped folder DW ships under
// content\missions\ has the exact 12-file stub set (24-32 bytes/file, magic
// MMAP/CMAP/CSPA/ATOC).
//
// Templates live in <AppContext.BaseDirectory>/lib/mission_template/; the host app
// copies them next to the assembly (csproj None Include + CopyToOutputDirectory).
// Throws FileNotFoundException if a template is missing.
//
// Folder name freeskate_<slug> matches the locator name minus the _locator suffix
// WorldLocatorFilesWriter emits.
public static class MissionStubsWriter
{
    private static readonly string[] Suffixes =
    {
        "_Pres.pmm", "_Pres.psm", "_Pres.pss", "_Pres.pst",
        "_Sim.pmm",  "_Sim.psm",  "_Sim.pss",  "_Sim.pst",
        "_Tex.pmm",  "_Tex.psm",  "_Tex.pss",  "_Tex.pst",
    };

    public static void Write(DlcSpec map, string outputDirectory, IList<string> writtenFiles)
    {
        ArgumentNullException.ThrowIfNull(map);
        ArgumentException.ThrowIfNullOrWhiteSpace(outputDirectory);
        ArgumentNullException.ThrowIfNull(writtenFiles);

        string worldLc = map.Slug.ToLowerInvariant();
        string missionName = "freeskate_" + worldLc;
        string missionDir = Path.Combine(outputDirectory, "content", "missions", missionName);
        Directory.CreateDirectory(missionDir);

        foreach (string suffix in Suffixes)
        {
            string dstPath = Path.Combine(missionDir, missionName + suffix);
            if (!MissionTemplateProvider.TryGetTemplateBytes(suffix, out byte[] templateBytes))
                throw new FileNotFoundException(
                    $"Mission stub template not found: mission_template{suffix}. " +
                    "Expected either an embedded resource or a disk fallback under lib\\mission_template\\.");
            File.WriteAllBytes(dstPath, templateBytes);
            writtenFiles.Add(dstPath);
        }
    }
}
