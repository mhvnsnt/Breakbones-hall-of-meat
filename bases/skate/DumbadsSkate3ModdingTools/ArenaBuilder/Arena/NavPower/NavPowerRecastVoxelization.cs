using DotRecast.Core;
using DotRecast.Core.Numerics;
using DotRecast.Recast;
using DotRecast.Recast.Geom;
using System.Numerics;

namespace Arena.NavMesh;

//
// Custom solid heightfield build for NavPower. Walkable triangles are split into two Recast area IDs:
// near-horizontal surfaces vs sloped (ramp) surfaces. Recast region/watershed code only merges spans that
// share the same area, so flat floors and ramps no longer collapse into one giant inclined polygon.
//
internal static class NavPowerRecastVoxelization
{
    // Same as RcRecast.RC_WALKABLE_AREA  -  flat-ish walkable ground.
    internal const int AreaFlatWalkable = RcRecast.RC_WALKABLE_AREA;

    // Second walkable area for sloped faces (ramps). Must be < 64 and non-zero.
    internal const int AreaSlopedWalkable = 62;

    //
    // Mirrors RcVoxelizations.BuildSolidHeightfield but uses MarkWalkableTrianglesFlatVsSloped.
    //
    internal static RcHeightfield BuildSolidHeightfield(
        RcContext ctx,
        IRcInputGeomProvider geomProvider,
        RcBuilderConfig builderCfg,
        NavPowerBuildOptions navOpts)
    {
        RcConfig cfg = builderCfg.cfg;
        var solid = new RcHeightfield(
            builderCfg.width,
            builderCfg.height,
            builderCfg.bmin,
            builderCfg.bmax,
            cfg.Cs,
            cfg.Ch,
            cfg.BorderSize);

        // Reuse one `areas` buffer across all chunks/meshes  -  previously a
        // fresh `int[ntris]` was allocated per chunk and immediately discarded
        // after RasterizeTriangles, producing seam-padded tiles' worth of
        // gen-0 churn per build. Grow on demand only.
        int[] areasBuf = Array.Empty<int>();

        foreach (RcTriMesh geom in geomProvider.Meshes())
        {
            float[] verts = geom.GetVerts();
            if (cfg.UseTiles)
            {
                RcVec2f tbmin = new(builderCfg.bmin.X, builderCfg.bmin.Z);
                RcVec2f tbmax = new(builderCfg.bmax.X, builderCfg.bmax.Z);
                List<RcChunkyTriMeshNode> nodes = geom.GetChunksOverlappingRect(tbmin, tbmax);
                foreach (RcChunkyTriMeshNode node in nodes)
                {
                    int[] tris = node.tris;
                    int ntris = tris.Length / 3;
                    if (areasBuf.Length < ntris) areasBuf = new int[ntris];
                    MarkWalkableTrianglesFlatVsSlopedInto(
                        cfg.WalkableSlopeAngle,
                        navOpts.FlatSurfaceMaxSlopeDegrees,
                        verts,
                        tris,
                        ntris,
                        areasBuf);
                    RcRasterizations.RasterizeTriangles(ctx, verts, tris, areasBuf, ntris, solid, cfg.WalkableClimb);
                }
            }
            else
            {
                int[] tris = geom.GetTris();
                int ntris = tris.Length / 3;
                if (areasBuf.Length < ntris) areasBuf = new int[ntris];
                MarkWalkableTrianglesFlatVsSlopedInto(
                    cfg.WalkableSlopeAngle,
                    navOpts.FlatSurfaceMaxSlopeDegrees,
                    verts,
                    tris,
                    ntris,
                    areasBuf);
                RcRasterizations.RasterizeTriangles(ctx, verts, tris, areasBuf, ntris, solid, cfg.WalkableClimb);
            }
        }

        return solid;
    }

    //
    // Per-triangle area: RcRecast.RC_NULL_AREA if too steep;
    // AreaFlatWalkable if face normal is within flatMaxSlopeDeg of horizontal;
    // otherwise AreaSlopedWalkable (still walkable under walkableSlopeDeg).
    //
    //
    // Legacy convenience overload  -  allocates a fresh int[nt] each
    // call. New code should use MarkWalkableTrianglesFlatVsSlopedInto
    // to reuse a caller-owned buffer across chunks.
    //
    internal static int[] MarkWalkableTrianglesFlatVsSloped(
        float walkableSlopeDeg,
        float flatMaxSlopeDeg,
        float[] verts,
        int[] tris,
        int nt)
    {
        var areas = new int[nt];
        MarkWalkableTrianglesFlatVsSlopedInto(walkableSlopeDeg, flatMaxSlopeDeg, verts, tris, nt, areas);
        return areas;
    }

    //
    // In-place variant of MarkWalkableTrianglesFlatVsSloped.
    // Writes the per-triangle area code into the first nt
    // slots of areasOut.
    //
    //
    // Tight inner loop:
    //
    // Reads vertex floats directly from verts  -  no
    // Vector3 struct construction per vertex.
    // Computes the face-normal cross product directly. Avoids
    // Vector3.Normalize (which has a MathF.Sqrt) by comparing
    // against squared thresholds: the slope check
    // norm.Y <= walkableThr is equivalent to
    // cross.Y < 0 || cross.Y² <= walkableThr² · |cross|²
    // for walkableThr ≥ 0 (cos of slope angle 0-90°). Same trick for
    // the flat-vs-sloped threshold. One sqrt -> zero per triangle, plus
    // fewer struct ops.
    //
    //
    internal static void MarkWalkableTrianglesFlatVsSlopedInto(
        float walkableSlopeDeg,
        float flatMaxSlopeDeg,
        float[] verts,
        int[] tris,
        int nt,
        int[] areasOut)
    {
        float walkableThr = MathF.Cos(walkableSlopeDeg * (MathF.PI / 180f));
        float flatDeg = Math.Min(flatMaxSlopeDeg, Math.Max(0.5f, walkableSlopeDeg - 0.5f));
        float flatThr = MathF.Cos(flatDeg * (MathF.PI / 180f));

        // Square the thresholds once; the inner loop compares squared values
        // against squared cross-product magnitude.
        float walkableThrSq = walkableThr * walkableThr;
        float flatThrSq = flatThr * flatThr;

        for (int i = 0; i < nt; i++)
        {
            int t = i * 3;
            int i0 = tris[t + 0] * 3;
            int i1 = tris[t + 1] * 3;
            int i2 = tris[t + 2] * 3;

            float v0x = verts[i0 + 0]; float v0y = verts[i0 + 1]; float v0z = verts[i0 + 2];
            float v1x = verts[i1 + 0]; float v1y = verts[i1 + 1]; float v1z = verts[i1 + 2];
            float v2x = verts[i2 + 0]; float v2y = verts[i2 + 1]; float v2z = verts[i2 + 2];

            float e1x = v1x - v0x, e1y = v1y - v0y, e1z = v1z - v0z;
            float e2x = v2x - v0x, e2y = v2y - v0y, e2z = v2z - v0z;

            // cross = e1 x e2
            float cx = e1y * e2z - e1z * e2y;
            float cy = e1z * e2x - e1x * e2z;
            float cz = e1x * e2y - e1y * e2x;

            float crossSq = cx * cx + cy * cy + cz * cz;
            if (crossSq <= 0f)
            {
                // Degenerate triangle  -  treat as too steep (null area).
                areasOut[i] = RcRecast.RC_NULL_AREA;
                continue;
            }

            // norm.Y <= walkableThr  ⇔  cy <= 0 || cy² <= walkableThr² · |cross|²
            // (walkableThr ∈ [0, 1] for slope angle 0°-90°).
            float cySq = cy * cy;
            if (cy <= 0f || cySq <= walkableThrSq * crossSq)
            {
                areasOut[i] = RcRecast.RC_NULL_AREA;
                continue;
            }

            areasOut[i] = cySq >= flatThrSq * crossSq ? AreaFlatWalkable : AreaSlopedWalkable;
        }
    }
}
