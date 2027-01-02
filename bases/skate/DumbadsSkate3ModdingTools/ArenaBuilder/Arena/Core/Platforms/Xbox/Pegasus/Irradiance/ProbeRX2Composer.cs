using Arena.Pegasus.Irradiance;

namespace Arena.Platforms.Xbox.Pegasus.Irradiance;

//
// Alias used by build pipelines for the X360 "Probe" (Irradiance) PSG composer.
// IrradianceData / IrradianceProbeData are cross-platform clean (docs/X360_Port_Deltas.md §7);
// thin wrapper over IrradiancePsgBuilder so callers searching for "Probe" + "RX2" find it.
//
public static class ProbeRX2Composer
{
    public const uint DefaultArenaId = IrradiancePsgBuilder.DefaultArenaId;

    // Build an X360 .rx2 byte stream containing N probes + TOC.
    public static byte[] Build(
        IReadOnlyList<Probe> probes,
        ulong tocAssetGuid,
        uint arenaId = DefaultArenaId)
        => IrradiancePsgBuilder.Build(probes, tocAssetGuid, arenaId);
}
