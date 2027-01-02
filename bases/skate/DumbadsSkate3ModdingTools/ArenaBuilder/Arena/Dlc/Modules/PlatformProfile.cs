using Arena.Format;

namespace Arena.Dlc
{
    // Target console. PS3 = loose tree + .big.edat (RPCS3); Xbox360 = skate3recomp
    // (rx2 arenas, raw unencrypted .big, Content-tree placement).
    public enum DlcPlatform
    {
        Ps3 = 0,
        Xbox360 = 1,
    }
}

namespace Arena.Dlc.Modules
{
    // Per-platform build knobs, threaded through the PSG writers + pack step so one
    // orchestrator produces either a PS3 or Xbox 360 package.
    // Arena              RW4 arena platform for GeneralArenaBuilder.Write
    // PsgExt             generated-arena extension (.psg / .rx2)
    // FeImageExt         FE menu location image extension (.rps3 / .rx2)
    // StreamToolPlatform Stream File Tool --platform= letter (p / x)
    // PackEdatSuffix     true = .big.edat (PS3); false = raw .big (X360)
    public sealed record PlatformProfile(
        ArenaPlatform Arena,
        string PsgExt,
        string FeImageExt,
        string StreamToolPlatform,
        bool PackEdatSuffix)
    {
        public static readonly PlatformProfile Ps3 =
            new(ArenaPlatform.Ps3, ".psg", ".rps3", "p", PackEdatSuffix: true);

        public static readonly PlatformProfile Xbox360 =
            new(ArenaPlatform.Xbox360, ".rx2", ".rx2", "x", PackEdatSuffix: false);

        public static PlatformProfile For(DlcPlatform platform) =>
            platform == DlcPlatform.Xbox360 ? Xbox360 : Ps3;
    }
}
