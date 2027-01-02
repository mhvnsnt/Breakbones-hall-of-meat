using System.Linq;
using System.Numerics;

namespace Arena.Scene;

public sealed class EditorScene
{
    public string PackageName { get; set; } = "MyDLC";

    // imported DISTs. empty on startup; user must load one before authoring/rendering.
    public List<Dist> Dists { get; } = new();

    // GLB-imported maps. siblings of Dists; both take part in ActiveMap resolution + scene tree.
    public List<GlbMap> GlbMaps { get; } = new();

    // id of the map being edited/rendered. Guid.Empty if none. resolves against Dists and GlbMaps.
    public Guid ActiveMapId { get; set; }

    // back-compat alias for pre-GlbMap callers. routes to ActiveMapId; reads Empty when a GlbMap is active.
    public Guid ActiveDistId
    {
        get => ActiveMap is Dist d ? d.Id : Guid.Empty;
        set => ActiveMapId = value;
    }

    public IMap? ActiveMap
    {
        get
        {
            foreach (Dist d in Dists)    if (d.Id == ActiveMapId) return d;
            foreach (GlbMap g in GlbMaps) if (g.Id == ActiveMapId) return g;
            return null;
        }
    }

    public Dist? ActiveDist => ActiveMap as Dist;
    public GlbMap? ActiveGlbMap => ActiveMap as GlbMap;

    public bool HasActiveMap => ActiveMap != null;
    public bool HasActiveDist => ActiveDist != null;

    public Dist CreateDist(string name, string? folderPath = null)
    {
        var d = new Dist { Name = name, FolderPath = folderPath };
        Dists.Add(d);
        return d;
    }

    public GlbMap CreateGlbMap(string name, string sourcePath)
    {
        var g = new GlbMap { Name = name, SourcePath = sourcePath };
        GlbMaps.Add(g);
        return g;
    }

    public bool RemoveDist(Guid id) => RemoveMap(id);

    // remove map by id from whichever collection owns it. promotes next map
    // (Dist first, then GlbMap); clears active id if none remain.
    public bool RemoveMap(Guid id)
    {
        bool removed = false;
        Dist? dist = Dists.FirstOrDefault(x => x.Id == id);
        if (dist != null) { Dists.Remove(dist); removed = true; }
        else
        {
            GlbMap? glb = GlbMaps.FirstOrDefault(x => x.Id == id);
            if (glb != null) { GlbMaps.Remove(glb); removed = true; }
        }
        if (!removed) return false;

        if (ActiveMapId == id)
        {
            // prefer another Dist, then any GlbMap, else clear (HasActiveMap == false)
            IMap? fallback = Dists.Cast<IMap>().Concat(GlbMaps).FirstOrDefault();
            ActiveMapId = fallback?.Id ?? Guid.Empty;
        }
        return true;
    }

    // pass-throughs to the active map's collections for existing callers (renderer, picker).
    // returns shared empty lists when no map is active; mutating callers (AddVolume, AddLocator)
    // MUST check HasActiveMap first.
    public List<TriggerVolume> TriggerVolumes => ActiveMap?.TriggerVolumes ?? _emptyTv;
    public List<Locator>       Locators       => ActiveMap?.Locators       ?? _emptyLoc;
    public List<Challenge>     Challenges     => ActiveMap?.Challenges     ?? _emptyCh;
    public List<ImportedMesh>  Meshes         => ActiveMap?.Meshes         ?? _emptyMesh;

    private static readonly List<TriggerVolume> _emptyTv  = new();
    private static readonly List<Locator>       _emptyLoc = new();
    private static readonly List<Challenge>     _emptyCh  = new();
    private static readonly List<ImportedMesh>  _emptyMesh = new();
}

// one imported/authored DIST. owns its trigger volumes, locators, challenges,
// imported PSG meshes. switching maps changes which are visible/editable.
public sealed class Dist : IMap
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public required string Name { get; set; }
    public string? FolderPath { get; set; }
    public List<TriggerVolume> TriggerVolumes { get; } = new();
    public List<Locator> Locators { get; } = new();
    public List<Challenge> Challenges { get; } = new();
    public List<ImportedMesh> Meshes { get; } = new();
}

// map imported from a Blender-authored .glb. mirrors Dist in every authoring
// dimension so scene tree, inspector, picker, rendering treat both the same via IMap.
// holds per-material physics/audio/pattern assignments plus spline data from
// named-empty knots (rails / AI paths / gates).
public sealed class GlbMap : IMap
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public required string Name { get; set; }
    // absolute path to source .glb. used to re-import meshes on reload
    // (GPU buffers not serialized) and to dedupe re-picks of the same file.
    public required string SourcePath { get; set; }
    public List<TriggerVolume> TriggerVolumes { get; } = new();
    public List<Locator> Locators { get; } = new();
    public List<Challenge> Challenges { get; } = new();
    public List<ImportedMesh> Meshes { get; } = new();
    // one entry per unique material name in the GLB. persisted in .cescn;
    // reconciled by name on re-import so edits survive Blender re-exports.
    public List<GlbMaterialAssignment> Materials { get; } = new();
    // one entry per spline from named-empty knots (Blender empties named
    // <prefix>_pt_<n>, or curve objects). read-only summary (name + point
    // count) shown as "Splines (N)" under the materials list.
    public List<ImportedSpline> Splines { get; } = new();
}

// one spline from named-empty knots. reset on every re-import (not reconciled
// by name like materials; source file is the truth for spline geometry).
public sealed class ImportedSpline
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public required string Name;
    public int PointCount;
}

// per-material physics/audio metadata authored in the editor. enum values
// match BlenRose's tables so emitting sidecar JSON / feeding ArenaBuilder is a direct cast.
public sealed class GlbMaterialAssignment
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public required string MaterialName { get; set; }
    public PhysicsSurface Physics { get; set; } = PhysicsSurface.Undefined;
    public AudioSurface Audio { get; set; } = AudioSurface.Undefined;
    public SurfacePattern Pattern { get; set; } = SurfacePattern.None;
    // BlenRose AttributorMaterialName class half (before the dot, e.g.
    // environmentsimple.default). defaults EnvironmentSimple per BlenRose.py:2392.
    public MaterialClass MaterialClass { get; set; } = MaterialClass.EnvironmentSimple;
    public bool ExcludeCollision { get; set; }
    public bool ExcludePres { get; set; }
}

public sealed class ImportedMesh
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public required string Name;
    public required string SourcePath;
    public uint VertexCount;
    public uint IndexCount;
    public Vector3 BoundsMin;
    public Vector3 BoundsMax;

    // world-space positions for CPU triangle ray tests.
    public Vector3[]? CpuPositions { get; init; }

    // triangle list (uint32 indices), length multiple of 3.
    public uint[]? CpuIndices { get; init; }

    // material name from the GLB primitive; null for PSF-loaded DIST meshes.
    public string? GlbMaterialName { get; init; }
}

// which DlcSpec section an authored object belongs to. drives scene-tree
// grouping and tells the manifest builder which row needs the data.
// Loose     = not placed under a section (sandbox/orphan).
// Freeskate = freeskate location row. each locator = one DLC menu entry;
// Category drives both offline and online groupings (online
// entries auto-derive from each Freeskate locator at export).
// Challenge = specific challenge (OwnerChallengeId set).
public enum OwnerKind { Loose, Freeskate, Challenge }

public sealed class TriggerVolume
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public string Name { get; set; } = "volume";
    public Vector3 Center { get; set; }
    public Vector3 HalfExtents { get; set; } = new(2, 2, 1);
    // X=pitch, Y=yaw, Z=roll (deg). composed via CreateFromYawPitchRoll(Y, X, Z).
    public Vector3 RotationDegrees { get; set; }

    // section this volume belongs to; drives scene tree grouping.
    public OwnerKind Owner { get; set; } = OwnerKind.Loose;
    // set when Owner == Challenge.
    public Guid? OwnerChallengeId { get; set; }
}

public sealed class Locator
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public string Name { get; set; } = "locator";
    public Vector3 Position { get; set; }
    // X=pitch, Y=yaw, Z=roll (deg).
    public Vector3 RotationDegrees { get; set; }
    public LocatorKind Kind { get; set; } = LocatorKind.Spawn;

    // section this locator belongs to.
    public OwnerKind Owner { get; set; } = OwnerKind.Loose;
    // set when Owner == Challenge.
    public Guid? OwnerChallengeId { get; set; }

    // FE menu category (only when Owner == Freeskate). each Freeskate locator
    // is its own DLC location entry: Name shows in the menu, Category groups
    // locators sharing a value (e.g. "Street" gathers "Rails" + "Downtown").
    // empty = default "Maps" catch-all.
    public string Category { get; set; } = "";
}

public enum LocatorKind { Spawn, ChallengeStart, FreeskateAnchor, Sub }

public sealed class Challenge
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public string Name { get; set; } = "challenge";
    public ChallengeType Type { get; set; } = ChallengeType.Ots;
    public Guid? StartLocatorId { get; set; }
    public Guid? ScoringVolumeId { get; set; }
    public Guid? DiscoveryBoundaryId { get; set; }
    public Guid? ChallengeBoundaryId { get; set; }
    // signup-phase ribbon arrow locator ({challengeKey}_vis_1 at export).
    public Guid? VisualSignupLocatorId { get; set; }

    // extra ribbon-arrow markers during the run (same style as signup ribbon).
    public List<Guid> InChallengeRibbonArrowLocatorIds { get; } = new();

    // chevron trail locators (ordered).
    public List<Guid> ChevronLocatorIds { get; } = new();

    public bool ReferencesVisualLocator(Guid locatorId) =>
        VisualSignupLocatorId == locatorId
        || InChallengeRibbonArrowLocatorIds.Contains(locatorId)
        || ChevronLocatorIds.Contains(locatorId);

    // set (or clear) the signup ribbon locator. signup arrow exports as
    // {challengeKey}_vis_1 via global-data SignUpIndicator; it must NOT also be
    // in the in-challenge ribbon/chevron lists or the builder re-emits it as an
    // in-challenge indicator (_vis_2...). removes the id from the other two
    // lists so a locator only ever has one role.
    public void SetSignupLocator(Guid? locatorId)
    {
        VisualSignupLocatorId = locatorId;
        if (locatorId is Guid id)
        {
            InChallengeRibbonArrowLocatorIds.Remove(id);
            ChevronLocatorIds.Remove(id);
        }
    }
    public int OwnedPoints { get; set; } = 250;
    public int KilledItPoints { get; set; } = 500;
    public int OnlineBonusXp { get; set; } = 1000;

    // Race-only authoring. used when Type == Race, ignored otherwise.
    // shape: 1 heat, 1 leg, N gates (matches stock SP race + MP death-race);
    // multi-heat/leg can come later. SceneToPackageInput expands this flat
    // gate list into RaceHeats[1].Legs[1].Gates[N].

    // ordered trigger-volume Ids the player passes through. last entry is the
    // FINISH gate per builder RaceVolumeNaming.BareGateName.
    public List<Guid> RaceGateVolumeIds { get; } = new();

    // heat time limit (whole sec). -> RaceHeatInput.TimeLimitSeconds -> challenge_race_heats.<i>.TimeLimit.
    public int RaceTimeLimitSeconds { get; set; } = 180;

    // "Killed It" time-to-beat (sec, fractional). -> RaceHeatInput.KilledItSeconds -> challenge_race_heats.<i>.KilledItTime.
    public float RaceKilledItSeconds { get; set; } = 90f;

    // default true: skipping a gate keeps racing instead of failing the heat.
    // -> ChallengeInput.RaceGateSkipable -> challenge_local_data.<key>.RaceGateSkipable.
    public bool RaceGateSkipable { get; set; } = true;

    // online "death race" variant. race folder's challenge_local_data row
    // gains _ol key suffix + IntroNIS/OnlineOutroNIS audio. -> ChallengeInput.IsDeathRace.
    public bool IsDeathRace { get; set; }

    // Skate-only authoring (Game of S.K.A.T.E.). used when Type == Skate. own
    // pipeline, not OTS-shaped. anchored to 10 retail spots (skate_{dwtn_01..04,
    // indu_01..03, univ_01..03}). per-spot: 1-2 SpotVolumes + ChallengeBoundary
    // + TurnBasedStartVolume + start/wait locators + 1-2 visual indicators.

    // 1-2 scoring volumes; each Id resolves to a TriggerVolume on the owning
    // map. order = runtime spot order. -> ChallengeInput.SkateSpotVolumeIds.
    public List<Guid> SkateSpotVolumeIds { get; } = new();

    // turn-based start volume. -> ChallengeInput.SkateTurnBasedStartVolumeId.
    public Guid? SkateTurnBasedStartVolumeId { get; set; }

    // wait locator. -> ChallengeInput.SkateWaitLocatorId.
    public Guid? SkateWaitLocatorId { get; set; }

    // 1-2 visual indicators. -> ChallengeInput.SkateVisualIndicatorLocatorIds.
    public List<Guid> SkateVisualIndicatorLocatorIds { get; } = new();

    // per-spot turn timer (sec), base default 15. -> ChallengeInput.SkateTimeLimitSeconds.
    public float SkateTimeLimitSeconds { get; set; } = 15f;

    // true = dwtn_01 profile per-instance challenge_global_data
    // (AvailableOnline+DebugOnly+WorldLocation). false (default) = "rest"
    // profile (Hash_2E4824C81FDAE87C + OwnedItReward + RequiredChallengeHull).
    // -> ChallengeInput.SkateUseDwtn01Profile.
    public bool SkateUseDwtn01Profile { get; set; }

    // OwnedItReward credits when SkateUseDwtn01Profile == false; base 2500.
    // -> ChallengeInput.SkateOwnedItRewardCredits.
    public int SkateOwnedItRewardCredits { get; set; } = 2500;
}

public enum ChallengeType { Ots, Otl, Photo, Film, Race, Skate }
