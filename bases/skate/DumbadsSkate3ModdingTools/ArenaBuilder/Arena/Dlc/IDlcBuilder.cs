using Arena.Dlc.Inputs;
using Arena.Dlc.Outputs;

namespace Arena.Dlc;

// Flags controlling post-staging steps. Default ctor matches the parameterless
// Build(input, outputDir): write the loose staging tree, no packing.
public sealed record BuildOptions
{
    // Run bigfile.exe over the staging tree, producing
    // outputDirectory/DlcFolder/custom_slug.big.edat.
    public bool PackBig { get; init; }

    // When OTS challenges are present, run Stream File Tool.exe over each
    // per-OTS cSim_Global folder to produce cSim_Global.psf. Independent from
    // PackBig since the PSF pack is also useful for the loose tree on a real
    // PS3 dev unit.
    public bool PackOtsPsf { get; init; }

    // When PackBig succeeded, delete the loose outputDirectory/data/ staging
    // tree so only the packed .big.edat remains. Off by default so users can
    // inspect what was built.
    public bool CleanStagingAfterPack { get; init; }

    // Target console. Ps3 (default) builds the loose tree + custom_slug.big.edat
    // for RPCS3/real PS3. Xbox360 targets skate3recomp: arenas as .rx2, package
    // packed into a raw unencrypted slug_00000000.big (no .edat), placed in the
    // recomp Content tree under ...\454108E6\00000002\ContentID\.
    public DlcPlatform Platform { get; init; } = DlcPlatform.Ps3;

    // Stage + pack both BIG and OTS PSFs in one shot.
    public static BuildOptions FullPack { get; } = new() { PackBig = true, PackOtsPsf = true };
}

// Entry point for any front-end (editor UI, CLI, batch tools). The impl may be
// a stub (manifest only), the full builder (VLT/PSF/BIG), or a hybrid. Callers
// just hand over a PackageInput and an output directory.
public interface IDlcBuilder
{
    // Builds the DLC. Returns a BuildResult with diagnostics and written files.
    // Never throws for content errors: those go in Diagnostics with Level=Error
    // and Status=Failed. Throws only for programmer errors (null inputs, etc.).
    BuildResult Build(PackageInput input, string outputDirectory);

    // Overload with build options (BIG packing, OTS PSF packing, etc.). Default
    // impl routes to the no-options overload for builders that don't support
    // options yet.
    BuildResult Build(PackageInput input, string outputDirectory, BuildOptions options) =>
        Build(input, outputDirectory);
}
