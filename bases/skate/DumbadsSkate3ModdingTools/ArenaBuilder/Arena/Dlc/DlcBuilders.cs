using Arena.Dlc.Modules.Orchestrator;

namespace Arena.Dlc;

// Factory for builder implementations. Front-ends call CreateDefault(),
// currently the only one: DlcBuildOrchestrator chains every module (DlcManifest,
// challengebanks, progressionbanks, framework VLT, per-OTS VLTs, FE language
// pack, locator PSGs, mission stubs, BIG pack).
public static class DlcBuilders
{
    public static IDlcBuilder CreateDefault() => new DlcBuildOrchestrator();
}
