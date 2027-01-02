using Arena.Pegasus.Collision;
using Arena.Format;
using Arena.NavMesh;

namespace Arena.Glb;

//
// Tile-based streaming output config. Layout:
// cPres_U_V_high: mesh PSGs for the cPres tile + full-res texture PSGs for any texture used by
// exactly one cPres tile (its owning tile).
// cPres_Global: full-res texture PSGs for any texture shared by two+ cPres tiles (promoted by
// TexturePlacementPlanner).
// cSim_U_V_high: collision data for the cSim tile.
// Mesh material channels reference the full GUID G; engine resolves it via cPres_Global (always
// resident) or the local cPres tile (always resident in the 3x3 window). In GlobalOnly, all
// presentation lands in cPres_Global and collision in cSim_Global.
//
public sealed record TileBuildOptions
{
    public float TileSize { get; init; } = WorldTileGrid.DefaultTileSize;
    public float OriginX { get; init; } = WorldTileGrid.DefaultOriginX;
    public float OriginY { get; init; } = WorldTileGrid.DefaultOriginY;
    public string TileSuffix { get; init; } = "high";

    //
    // Target console for emitted PSG/arena files. PS3 = .psg (magic "ps3"); Xbox 360 = .rx2 (magic
    // "xb2"). Mesh + texture use X360-specific composers; collision/AIPath/irradiance/NavPower/
    // WorldPainter are cross-platform-clean and differ only in the arena header emitted.
    //
    public ArenaPlatform TargetPlatform { get; init; } = ArenaPlatform.Ps3;

    // File extension: .psg (PS3) or .rx2 (Xbox 360).
    public string PsgExtension => TargetPlatform == ArenaPlatform.Xbox360 ? ".rx2" : ".psg";

    // Cap: max tiles one triangle may cover. Guards against corrupt/wildly-scaled geometry.
    public int MaxTilesPerTriangle { get; init; } = 4096;

    // Cap: reject tile indices outside this absolute range. Guards against bad transforms pushing geometry far away.
    public int MaxAbsoluteTileIndex { get; init; } = 2048;

    //
    // Cap: max PSG outputs per build. 0 = unlimited. Large arena builds (10k+ PSGs) need
    // unlimited; a positive value aborts when exceeded.
    //
    public int MaxOutputPsgFiles { get; init; } = 0;

    //
    // Max mesh parts (materials) per mesh PSG. Real game cPres PSGs use ~29-30. Parts from
    // multiple GLBs merge into one PSG up to this limit.
    //
    public int MaxMeshesPerPsg { get; init; } = 30;

    // Soft cap on unique vertices per render mesh PSG. Oversized tile output splits into more PSGs before writing.
    public int MaxVerticesPerMeshPsg { get; init; } = 30000;

    // cPres prefix for presentation (mesh) tiles.
    public const string CPresPrefix = "cPres";

    // cSim prefix for collision tiles. No global folder for cSim in tiled mode.
    public const string CSimPrefix = "cSim";

    //
    // cPres global folder: used by GlobalOnly (no tiles) and the per-build shared-texture
    // collection. Holds mesh PSGs (in GlobalOnly) and texture PSGs.
    //
    public const string CPresGlobalFolder = "cPres_Global";

    // cSim global folder for a single collision output when not tiling.
    public const string CSimGlobalFolder = "cSim_Global";

    //
    // When true, don't tile: presentation (mesh + textures) goes to CPresGlobalFolder and collision
    // to CSimGlobalFolder. Combinable with CPresOnly.
    //
    public bool GlobalOnly { get; init; }

    // Build only mesh + texture PSGs (no collision). With GlobalOnly, only CPresGlobalFolder is created.
    public bool CPresOnly { get; init; }

    // Build only collision PSGs (no cPres). With GlobalOnly, only CSimGlobalFolder is created.
    public bool CSimOnly { get; init; }

    //
    // Suffix appended to every cPres/cSim folder name (e.g. "_proxy"). Yields cPres_50_50_high_proxy,
    // cPres_Global_proxy. Usually set when the DIST/map name contains "_Proxy". Only the cPres stream
    // has a real engine _proxy suffix (cPres_%d_%d_high_proxy at 0x8229afb4); cSim proxy folders are a builder convention.
    //
    public string FolderSuffix { get; init; } = "";

    // Normal-map synth strength for auto-generated normals (when a normal texture is missing).
    public float? NormalSynthStrength { get; init; }

    // Normal-map synth level for auto-generated normals.
    public float? NormalSynthLevel { get; init; }

    // Normal-map synth blur/sharp amount for auto-generated normals.
    public float? NormalSynthBlurSharp { get; init; }

    //
    // When true (and not CPresOnly), emit one Skate-style NavPower PSG per collision tile beside
    // collision/WP (tNavPowerData + BabelFlux legacy v23 graph). Coarse XZ bucketing of collision
    // triangles as placeholder areas.
    //
    public bool EmitNavPower { get; init; }

    //
    // When true (default), a DMO_*.glb placement emits a DMOData census in its cSim tile. False =
    // build/register the model into cSim_Global but place nothing (bisects model-arena vs census crashes).
    //
    public bool EmitDmoCensus { get; init; } = true;

    // Build DMO models with no gameplay (no grinds/grabs/hotpoints, empty EmbeddedData). Bisects
    // whether a load crash is in gameplay wiring or the core model.
    public bool DmoBareModel { get; init; }

    // Physical behavior of placed DMOs. Default = movable/throwable prop with box inertia + spin
    // damping (grabbing works, rests naturally instead of self-uprighting). DmoPhysics.StaticObstacle = immovable.
    public DmoPhysics DmoPhysics { get; init; } = DmoPhysics.MovableProp();

    //
    // DMO collision grid resolution. 20 (default) = voxel-decompose the mesh into multiple shape-hugging
    // box colliders in MappedArray-B (matches the DMO-physics tuner preview + na_zd-audited N-box layout).
    // 0 = legacy single AABB (byte-faithful to the stock cube); higher = more, tighter boxes. rw::physics
    // collides a dynamic DMO as its MappedArray-B boxes, so this drives real in-game collision.
    //
    public int DmoColliderResolution { get; init; } = 20;

    //
    // When true (default), the DMO model rx2 is written loose to DmoLooseFolder as
    // <name>__<category>__<AssetID>.rx2 instead of into CSimGlobalFolder. Loose model is
    // NOT packed into the cSim stream; Arena.Dlc.Core stages it to content/dynamic/model/dynamic/<category>/
    // (dropper) + a bank cPres (world spawn), then repacks. DMOData census still goes into the map cSim tile.
    // False = legacy cSim_Global model write.
    //
    public bool DmoLooseModel { get; init; } = true;

    // Loose-DMO output folder inside the DIST, consumed by Arena.Dlc.Core's DMO registrar.
    public const string DmoLooseFolder = "dmo";

    //
    // fe_park_categories key a loose DMO is filed under (delivery folder + dropper grouping) when the
    // GLB name encodes none. Default "dmo_boxes". Baked into the loose filename's <category> field.
    //
    public string DmoCategory { get; init; } = "dmo_boxes";

    // NavPower/Recast options for emitting NavPower PSGs. All nav tuning lives in NavPowerBuildOptions.
    public NavPowerBuildOptions NavPower { get; init; } = new();
}
