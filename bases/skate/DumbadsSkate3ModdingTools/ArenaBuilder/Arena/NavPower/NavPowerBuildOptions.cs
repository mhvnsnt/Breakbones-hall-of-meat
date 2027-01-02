namespace Arena.NavMesh;

// Build parameters for NavGraph generation from collision triangles via DotRecast.
public sealed class NavPowerBuildOptions
{
    // Legacy NavGraph header descriptor: four floats (buildScale, voxSize, radius, step) in the
    // 312-byte NavGraphHeader on disk. The runtime BFS planner reads them; must match retail
    // (0.12, 0.35, 0.20, 1.60) even when Recast uses different voxel/agent parameters.
    // Retail m_buildScale written into the legacy NavGraph header.
    public float HeaderBuildScale { get; init; } = 0.12f;
    // Retail m_voxSize in the header (0.35 across all 105 DIST_University graphs).
    public float HeaderVoxSize { get; init; } = 0.35f;
    // Retail m_radius in the header (0.20 across all 105 DIST_University graphs).
    public float HeaderRadius { get; init; } = 0.20f;
    // Retail m_step in the header (1.60 across all 105 DIST_University graphs).
    public float HeaderStep { get; init; } = 1.60f;

    // Recast voxelisation: DotRecast build params, independent of the Header* descriptors above.
    // The Header* floats are read by the runtime BFS planner after load; Recast needs finer voxels
    // and a smaller erosion radius to trace thin geometry (rails, walls, stair edges).

    // XZ voxel size (metres). Slightly coarser default reduces accidental rail-top walkability.
    public float VoxelSize { get; init; } = 0.1f;

    // Voxel height on the Y axis (metres). Keep in lockstep with XZ voxel size for predictable step quantization.
    public float VoxelHeight { get; init; } = 0.05f;

    //  Agent shape 
    // Minimum clearance height above the floor for a walkable span (metres).
    public float AgentHeight { get; init; } = 1.80f;

    //
    // Agent XZ radius for erosion (metres). 0.40 m increases wall/rail clearance so narrow strips
    // are less likely to be considered walkable. Independent of HeaderRadius.
    //
    public float AgentRadius { get; init; } = 0.30f;

    //
    // Maximum step height between adjacent heightfield columns (metres). Lower default prevents
    // nearby-but-higher flat surfaces from being merged into one walkable region.
    // Independent of HeaderStep.
    //
    public float AgentMaxClimb { get; init; } = 0.24f;

    //
    // Maximum walkable slope in degrees. Reduced default avoids sloped/near-vertical bleed into rails or facades.
    //
    public float AgentMaxSlope { get; init; } = 42f;

    //
    // Triangles whose normal is within this many degrees of vertical (Y-up) use the default Recast
    // walkable area id; steeper but still walkable faces use a second area id so watershed regions do not
    // merge flat floors with ramps into one inclined polygon.
    //
    public float FlatSurfaceMaxSlopeDegrees { get; init; } = 3f;

    //  Recast span filters (stairs / ledges) 
    // Recast low-hanging obstacle filter.
    public bool FilterLowHangingObstacles { get; init; } = true;

    //
    // Recast ledge filter. Enabled to prevent pedestrians being routed onto cliff edges.
    // With AgentMaxClimb=0.40 this is safe  -  stair treads are not aggressively removed.
    //
    public bool FilterLedgeSpans { get; init; } = true;

    // Recast filter that removes spans with low ceiling clearance.
    public bool FilterWalkableLowHeightSpans { get; init; } = true;

    //  Region merging 
    // Minimum region area in voxels² before it is discarded.
    public int RegionMinSize { get; init; } = 1;

    //
    // Region area below which a region is merged into a larger neighbour.
    //
    public int RegionMergeSize { get; init; } = 10;

    //  Polygon mesh 
    //
    // Maximum edge length in <b>world metres</b> for contour simplification.
    // Large-world global builds must stay under the ~65k Recast contour-vertex cap before BuildPolyMesh;
    // MONOTONE + flat/ramp area split increases vertex count, so defaults are slightly coarser than ideal per-tile builds.
    //
    public float EdgeMaxLen { get; init; } = 0.6f;

    //
    // Maximum allowed contour simplification error (voxels).
    //
    public float EdgeMaxError { get; init; } = 0.35f;

    // Maximum number of vertices per polygon. NavPower supports up to 127; 6 is typical retail.
    public int MaxVertsPerPoly { get; init; } = 24;

    //
    // Remove disconnected nav-mesh surface blobs (islands) whose total XZ area is below this
    // threshold (square metres).  Thin strips on railings, bench tops, or other elevated geometry
    // that has no walkable connection to the main floor form small isolated components and are
    // removed.  Polygons that belong to a large connected surface are always kept regardless of
    // their individual polygon shape.  Set to <= 0 to disable island culling entirely.
    //
    public float MinIslandAreaSqMeters { get; init; } = 8.0f;

    //  Detail mesh 
    // Detail mesh sampling distance (world units). Must be >= cs * 2 to avoid DotRecast hull triangulation bugs on large meshes.
    public float DetailSampleDist { get; init; } = 1.0f;

    // Maximum height error for detail mesh vertices (world units).
    public float DetailSampleMaxError { get; init; } = 0.01f;

    //
    // Enable Recast detail mesh generation (RcPolyMeshDetail). This can improve surface fidelity,
    // but may increase build cost and can trigger DotRecast per-poly detail triangulation limits on very large meshes.
    //
    public bool BuildMeshDetail { get; init; } = false;

    //
    // Upper safety bound for attempting a single global Recast build, expressed as estimated
    // XZ voxels: (worldWidth * worldHeight) / (VoxelSize^2).
    // If the estimate exceeds this value, the pipeline should switch to per-tile generation.
    //
    public double GlobalMaxEstimatedVoxels { get; init; } = 12_000_000d;

    //
    // When true, per-tile NavPower Recast includes a thin XZ halo of neighbor collision so erosion
    // is evaluated against true seam context; output is still cropped to nominal tile bounds.
    //
    public bool IncludeNeighborSeams { get; init; } = true;

    //
    // Optional directory path for diagnostic OBJ exports. When set, writes
    // {dir}/navdebug_{U}_{V}_input.obj and {dir}/navdebug_{U}_{V}_navmesh.obj.
    //
    public string? DumpObjDir { get; init; }

    //  NavPower layer mapping 
    //
    // Maps collision surface IDs to NavPower layer_index values (stored in area flags2).
    // Retail DIST_University uses layers 2 (primary), 20, and 30. When null or when a surface ID
    // has no entry, the DefaultNavPowerLayer is used.
    //
    public IReadOnlyDictionary<int, int>? SurfaceIdToNavLayer { get; init; }

    //
    // Default NavPower layer_index for surfaces not found in SurfaceIdToNavLayer.
    // Retail predominant layer is 2 (64% of areas in DIST_University).
    //
    public int DefaultNavPowerLayer { get; init; } = 2;

    //  Legacy 
    // Hard cap on static areas per tile (KD + graph size).
    public int MaxAreas { get; init; } = 4096;

    // XZ cell size kept for fallback / legacy callers.
    public float CellSize { get; init; } = 4f;

    //
    // World-space XZ pad for Recast when merging neighbor cSim collision (see tile build pipeline).
    // Matches Recast-style border: agent radius in voxels plus a few cells so erosion sees context across tile seams.
    //
    public float ComputeNavSeamPadWorld()
    {
        int radiusVx = Math.Max(1, (int)MathF.Ceiling(AgentRadius / VoxelSize));
        return (radiusVx + 4) * VoxelSize;
    }
}
