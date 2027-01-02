using System.Linq;
using Arena.Dlc.Inputs;

namespace Arena.Scene;

// one-way conversion from the editor's runtime scene (mutable types + Veldrid
// GPU resources) into the immutable PackageInput that Arena.Dlc.Core consumes.
// keeps the editor/library boundary clean: neither references the other's types.
//
// one DIST can contribute MANY MapInputs: each locator with Owner == Freeskate
// is a separate FE menu entry (3 freeskate locators = 3 MapInputs sharing
// DistFolderPath, each with its own Name/Category/spawn). slug uniqueness comes
// from each locator's name; collisions get _2, _3, ... like MinimalDlcBuilder.
public static class SceneToPackageInput
{
    public static PackageInput Convert(EditorScene scene, string? packageNameOverride = null)
    {
        var maps = new List<MapInput>();

        foreach (var d in scene.Dists)
        {
            // skip folderless DISTs (authoring-only, nothing to layer content onto)
            if (string.IsNullOrWhiteSpace(d.FolderPath)) continue;

            // materialize per-DIST authored content once. every Location
            // (= Freeskate locator) shares the same trigger volumes/locators/
            // challenges: authored against the DIST geometry, not duplicated.
            var convertedChallenges = d.Challenges.Select(c =>
            {
                ChallengeKind kind = c.Type switch
                {
                    ChallengeType.Otl => ChallengeKind.Otl,
                    ChallengeType.Photo => ChallengeKind.Photo,
                    ChallengeType.Film => ChallengeKind.Film,
                    ChallengeType.Race => ChallengeKind.Race,
                    ChallengeType.Skate => ChallengeKind.Skate,
                    _ => ChallengeKind.Ots,
                };

                // race authoring is 1 heat / 1 leg / N gates: flatten the gate-
                // volume list into the builder's nested heat/leg/gate input.
                // empty list = empty RaceHeats = validator error (no silent gate fabrication).
                IReadOnlyList<RaceHeatInput> raceHeats = Array.Empty<RaceHeatInput>();
                if (kind == ChallengeKind.Race && c.RaceGateVolumeIds.Count > 0)
                {
                    var gates = c.RaceGateVolumeIds
                        .Select(volId => new RaceGateInput { TriggerVolumeId = volId })
                        .ToList();
                    raceHeats = new[]
                    {
                        new RaceHeatInput
                        {
                            TimeLimitSeconds = c.RaceTimeLimitSeconds,
                            KilledItSeconds = c.RaceKilledItSeconds,
                            Legs = new[]
                            {
                                new RaceLegInput { Gates = gates },
                            },
                        },
                    };
                }

                return new ChallengeInput
                {
                    Id = c.Id,
                    Name = c.Name,
                    Kind = kind,
                    StartLocatorId = c.StartLocatorId,
                    ScoringVolumeId = c.ScoringVolumeId,
                    DiscoveryBoundaryId = c.DiscoveryBoundaryId,
                    ChallengeBoundaryId = c.ChallengeBoundaryId,
                    VisualSignupLocatorId = c.VisualSignupLocatorId,
                    // signup locator ships as _vis_1 via SignUpIndicator; must
                    // never also be in the in-challenge ribbon/chevron lists or
                    // the builder re-emits it as _vis_2.... editor enforces this
                    // (Challenge.SetSignupLocator), but filter here too for
                    // scenes saved before that fix.
                    InChallengeRibbonArrowLocatorIds = c.InChallengeRibbonArrowLocatorIds
                        .Where(id => id != c.VisualSignupLocatorId).ToList(),
                    ChevronLocatorIds = c.ChevronLocatorIds
                        .Where(id => id != c.VisualSignupLocatorId).ToList(),
                    OwnedPoints = c.OwnedPoints,
                    KilledItPoints = c.KilledItPoints,
                    OnlineBonusXp = c.OnlineBonusXp,
                    RaceHeats = raceHeats,
                    RaceGateSkipable = c.RaceGateSkipable,
                    IsDeathRace = c.IsDeathRace,
                    SkateSpotVolumeIds = c.SkateSpotVolumeIds.ToList(),
                    SkateTurnBasedStartVolumeId = c.SkateTurnBasedStartVolumeId,
                    SkateWaitLocatorId = c.SkateWaitLocatorId,
                    SkateVisualIndicatorLocatorIds = c.SkateVisualIndicatorLocatorIds.ToList(),
                    SkateTimeLimitSeconds = c.SkateTimeLimitSeconds,
                    SkateUseDwtn01Profile = c.SkateUseDwtn01Profile,
                    SkateOwnedItRewardCredits = c.SkateOwnedItRewardCredits,
                };
            }).ToList();

            var convertedTriggers = d.TriggerVolumes.Select(v => new TriggerVolumeInput
            {
                Id = v.Id,
                Name = v.Name,
                Center = v.Center,
                HalfExtents = v.HalfExtents,
                RotationDegrees = v.RotationDegrees,
            }).ToList();

            var convertedLocators = d.Locators.Select(l => new LocatorInput
            {
                Id = l.Id,
                Name = l.Name,
                Position = l.Position,
                RotationDegrees = l.RotationDegrees,
                Kind = l.Kind switch
                {
                    Arena.Scene.LocatorKind.ChallengeStart  => Arena.Dlc.Inputs.LocatorKind.ChallengeStart,
                    Arena.Scene.LocatorKind.FreeskateAnchor => Arena.Dlc.Inputs.LocatorKind.FreeskateAnchor,
                    Arena.Scene.LocatorKind.Sub             => Arena.Dlc.Inputs.LocatorKind.Sub,
                    _                                           => Arena.Dlc.Inputs.LocatorKind.Spawn,
                },
            }).ToList();

            // each Freeskate locator becomes its own MapInput. slug from the
            // locator name, append _2/_3/... on collision (MinimalDlcBuilder UiLocation flow).
            var freeskateLocators = d.Locators.Where(l => l.Owner == OwnerKind.Freeskate).ToList();
            if (freeskateLocators.Count == 0)
            {
                // fallback: a DIST with no Freeskate locators still becomes one
                // MapInput so the build doesn't drop it silently (validator warns separately).
                maps.Add(new MapInput
                {
                    DistFolderPath = d.FolderPath!,
                    DisplayName = d.Name,
                    Challenges = convertedChallenges,
                    TriggerVolumes = convertedTriggers,
                    Locators = convertedLocators,
                });
                continue;
            }

            var usedSuffixes = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for (int i = 0; i < freeskateLocators.Count; i++)
            {
                Locator loc = freeskateLocators[i];
                string baseSuffix = string.IsNullOrWhiteSpace(loc.Name) ? $"loc_{i + 1}" : loc.Name.Trim();
                string candidate = ToSlug(baseSuffix);
                if (string.IsNullOrEmpty(candidate)) candidate = $"loc_{i + 1}";

                string unique = candidate;
                int n = 2;
                while (!usedSuffixes.Add(unique))
                {
                    unique = $"{candidate}_{n}";
                    n++;
                }

                // challenges attach to exactly ONE freeskate location, not every
                // one (MinimalDlcBuilder/ModernMainForm.cs:582-608 per-UiLocation
                // IncludeOts checkbox). copying convertedChallenges to every
                // MapInput duped row keys (2 locations + 1 challenge = 2 MapInputs
                // with the same challenge) -> validator hard fail. until the editor
                // has a per-locator OTS toggle, park all challenges on the FIRST
                // freeskate location; the rest are pure freeskate menu entries.
                var challengesForThisMap = i == 0
                    ? convertedChallenges
                    : new List<ChallengeInput>();

                maps.Add(new MapInput
                {
                    DistFolderPath = d.FolderPath!,
                    DisplayName = string.IsNullOrWhiteSpace(loc.Name) ? d.Name : loc.Name,
                    Section = string.IsNullOrWhiteSpace(loc.Category) ? null : loc.Category.Trim(),
                    SlugSuffix = unique,
                    SpawnX = loc.Position.X,
                    SpawnY = loc.Position.Y,
                    SpawnZ = loc.Position.Z,
                    SpawnYaw = loc.RotationDegrees.Y,
                    Challenges = challengesForThisMap,
                    TriggerVolumes = convertedTriggers,
                    Locators = convertedLocators,
                });
            }
        }

        // caller override (Export DLC prompt) wins, else scene's remembered name, else "MyDLC"
        string name = !string.IsNullOrWhiteSpace(packageNameOverride)
            ? packageNameOverride!
            : (string.IsNullOrWhiteSpace(scene.PackageName) ? "MyDLC" : scene.PackageName);

        return new PackageInput
        {
            PackageName = name,
            Maps = maps,
        };
    }

    private static string ToSlug(string s)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        return new string(s.ToLowerInvariant()
            .Where(c => char.IsLetterOrDigit(c) || c == '_').ToArray());
    }
}
