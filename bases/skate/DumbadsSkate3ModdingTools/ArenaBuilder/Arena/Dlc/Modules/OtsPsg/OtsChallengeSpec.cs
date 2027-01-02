using Arena;
using Arena.Dlc.Builders;
using Arena.Dlc.Modules.DlcManifest;
using Arena.Dlc.Modules.DlcManifest.Vlt;
using Arena.Dlc.Modules.LocatorPsg;

namespace Arena.Dlc.Modules.OtsPsg;

// Declarative description of one Own-The-Spot challenge.
//
// Drives every output the builder needs to emit for a single OTS challenge:
// • cSim_Global PSG (trigger volumes + locators) via OtsPsgBuilder
// • boundary/<key>.xml (polygon footprint)
// • stream/<key>.xml (one StreamTile)
// • content/missions/<key>/<key>_Sim.loc (locator transforms, XML)
// • 12 stub manifest files (.pmm/.psm/.pss/.pst per type)
// • Vault rows in db/challenge_local_data/<key>.vlt (per-instance, 2 rows)
// • Vault rows in db/challengebanks/dlc_<pkg>.vlt (7 new rows + family templates)
// • Vault rows in db/dlc_<pkg>_local_data_framework.vlt (family rows)
// • Vault rows in db/challenge_local_data/dlc_<pkg>_own_the_spots.vlt (anchor)
// • Language pack entries: ID_CHALLENGE_<UPPER>_TITLE / _DESC
public sealed record OtsChallengeSpec
{
    // Unique challenge key, e.g. "ots_user_01". Drives every filename and
    // vault row key.
    public required string ChallengeKey { get; init; }

    // The map this challenge belongs to. Provides DistKey, WorldStreamName,
    // and the world's MapCategory.
    public required DlcSpec Map { get; init; }

    // Display title shown in the challenge menu, e.g. "Loading Dock OTS".
    public required string DisplayTitle { get; init; }

    // Short description shown under the title.
    public required string Description { get; init; }

    // Trigger volumes  -  `challengeboundary` (outer) and `scoringboundary`
    // (inner). The scoring boundary doubles as the EnteredVolume gate that
    // arms the run.
    public required IReadOnlyList<OtsTriggerVolume> Triggers { get; init; }

    // Sub-locator named transforms (optional {key}_chev_*, startlocator,
    // vis_*, waitlocator, etc.).
    public required IReadOnlyList<LocationDescDataBuilder.SubLocSpec> SubLocators { get; init; }

    // Main anchor locator transform (used for the parent tLocationDesc).
    public required Transform44 AnchorTransform { get; init; }

    // Points needed for the "Owned It" tier.
    public int OwnedPoints { get; init; } = 100;

    // Points needed for the "Killed It" tier.
    public int KilledItPoints { get; init; } = 300;

    // When non-null/non-empty, emits one tRequiredChallengeHull element: IDA defines this type as
    // sizeof 0x4 with a single const char *HullName  -  not tTriggerVolumeInstanceID
    // (VolumeName + u64 VolumeID, 0x10). We write HullName as <b>0 on disk</b> and
    // register a <b>PtrN bin fixup</b> (blob+8 -> AddString). Default null = empty array.
    public string? RequiredChallengeHullStringRef { get; init; }

    // Stream tile coordinates (cx, cy). Falls back to (150, -50) if null.
    public (int Cx, int Cy)? StreamTileCenter { get; init; }

    // Location-kind u32 at +0x08 inside each Sk8::Challenge::tVisualEditorData
    // entry in challenge_local_data VisualIndicators. Retail OTS:
    // Danny Way ots_dwmc_01.xml uses 0x3C; stock city
    // ots_dwtn_01.xml (documentation/AttribXMLDump_StockGame_ots_audit) uses 0x58
    // with a different ribbon-key pattern  -  see StockOtsStyleAllArrowRibbonKeys.
    // Other challenge types use other kinds on their rows (race challenge_local_data often
    // 0x08, photo 0x60)  -  run Dumping Tools/visual_indicators_attrib_audit.py on
    // documentation/**/*.xml for a full histogram.
    public uint VisualIndicatorLocationKind { get; init; } = 0x3Cu;

    // When <see langword="false"/> (default), OtsLocalDataVltBuilder emits VisualIndicators for
    // {key}_chev_* with ribbon_indicator + retail secondary key hash
    // (VltBinHelpers.RibbonIndicatorSecondarySpotKeyHash), and {key}_vis_2.. with
    // ribbon_indicator/arrow ({key}_vis_1 signup is excluded  -  see SignUpIndicator on global rows).
    // Per-sub string override:
    // LocationDescDataBuilder.SubLocSpec.RibbonIndicatorCollectionKey.
    // When <see langword="true"/>, every VisualIndicators slot uses arrow (stock
    // ots_dwtn_01.xml-style; location-kind often 0x58).
    public bool StockOtsStyleAllArrowRibbonKeys { get; init; }

    //  Derived names / hashes 

    // Locator name used by row D's Location/MapStartLocation. Convention:
    // `<challengeKey>_challengelocator_01`, matching retail DW's
    // `ots_dwmc_01_challengelocator_01`.
    public string AnchorName => $"{ChallengeKey}_challengelocator_01";

    // HAL ID for the FE Title field.
    public string TitleHalId => $"ID_CHALLENGE_{ChallengeKey.ToUpperInvariant()}_TITLE";

    // HAL ID for the FE Description field.
    public string DescHalId => $"ID_CHALLENGE_{ChallengeKey.ToUpperInvariant()}_DESC";

    // Stable per-tier hash key for the Owned objectives_group row.
    public ulong OwnedTierHash => Lookup8Hash.HashString($"{ChallengeKey}_objectives_owned");

    // Stable per-tier hash key for the KilledIt objectives_group row.
    public ulong KilledItTierHash => Lookup8Hash.HashString($"{ChallengeKey}_objectives_killedit");

    // Stable hash key for the per-tier objective definition.
    public ulong ObjectiveDefHash => Lookup8Hash.HashString($"{ChallengeKey}_objective_def");

    // World-XZ AABB enclosing all trigger polygons. Used for boundary.xml +
    // stream tile fallback.
    public (float MinX, float MinZ, float MaxX, float MaxZ) WorldAabbXZ()
    {
        if (Triggers.Count == 0) return (0, 0, 0, 0);
        float minX = float.PositiveInfinity, minZ = float.PositiveInfinity;
        float maxX = float.NegativeInfinity, maxZ = float.NegativeInfinity;
        foreach (var t in Triggers)
            foreach (var p in t.Polygon)
            {
                if (p.X < minX) minX = p.X;
                if (p.X > maxX) maxX = p.X;
                if (p.Z < minZ) minZ = p.Z;
                if (p.Z > maxZ) maxZ = p.Z;
            }
        return (minX, minZ, maxX, maxZ);
    }

    // Polygon used for `boundary/<key>.xml`. Picks the volume whose
    // canonical name contains "challengeboundary" (the outer "must stay
    // inside" zone). Falls back to the first trigger if no name matches.
    public IReadOnlyList<(float X, float Z)> BoundaryPolygon
    {
        get
        {
            if (Triggers.Count == 0) return Array.Empty<(float, float)>();
            foreach (var t in Triggers)
                if (t.Name != null && t.Name.Contains("challengeboundary", StringComparison.OrdinalIgnoreCase))
                    return t.Polygon;
            return Triggers[0].Polygon;
        }
    }
}
