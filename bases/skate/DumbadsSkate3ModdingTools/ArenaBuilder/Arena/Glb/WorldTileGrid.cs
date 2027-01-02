using System.Globalization;
using System.Numerics;
using System.Runtime.CompilerServices;

namespace Arena.Glb;

// Assigns world-space geometry to streaming tiles.
public static class WorldTileGrid
{
    // tiling horizontal plane is X/Z; Y is vertical and must not affect tile assignment
    private const float TileEpsilon = 1e-5f;
    // tolerate tiny float drift from import/export near exact tile boundaries
    private const float BoundarySnapTolerance = 1e-3f;

    public readonly record struct TileKey(int U, int V);

    public const float DefaultTileSize = 100.0f;
    public const float DefaultOriginX = 0.0f;
    public const float DefaultOriginY = 0.0f;

    public static TileKey GetTileForPoint(
        Vector3 point,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY)
    {
        ValidateTileSize(tileSize);

        int u = (int)MathF.Floor((point.X - originX) / tileSize);
        int v = (int)MathF.Floor((point.Z - originY) / tileSize);
        return new TileKey(u, v);
    }

    //
    // Inclusive tile index range for an XZ bounds rect. Epsilon on max edges so exact
    // boundary values don't spill into the next tile.
    //
    public static (int UMin, int UMax, int VMin, int VMax) GetTileRangeForBoundsXY(
        float minX,
        float maxX,
        float minZ,
        float maxZ,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY)
    {
        ValidateTileSize(tileSize);
        minX = SnapCoordToTileBoundary(minX, tileSize, originX);
        maxX = SnapCoordToTileBoundary(maxX, tileSize, originX);
        minZ = SnapCoordToTileBoundary(minZ, tileSize, originY);
        maxZ = SnapCoordToTileBoundary(maxZ, tileSize, originY);
        int uMin = (int)MathF.Floor((minX - originX) / tileSize);
        int uMax = (int)MathF.Floor(((maxX - originX) / tileSize) - TileEpsilon);
        int vMin = (int)MathF.Floor((minZ - originY) / tileSize);
        int vMax = (int)MathF.Floor(((maxZ - originY) / tileSize) - TileEpsilon);
        if (uMax < uMin) uMax = uMin;
        if (vMax < vMin) vMax = vMin;
        return (uMin, uMax, vMin, vMax);
    }

    // XZ bounds for a tile key.
    public static (float MinX, float MaxX, float MinZ, float MaxZ) GetTileBoundsXY(
        TileKey tile,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY)
    {
        ValidateTileSize(tileSize);
        float minX = originX + tile.U * tileSize;
        float maxX = minX + tileSize;
        float minZ = originY + tile.V * tileSize;
        float maxZ = minZ + tileSize;
        return (minX, maxX, minZ, maxZ);
    }

    public static TileKey GetTileForBounds(
        (Vector3 Min, Vector3 Max) bounds,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY)
    {
        var center = (bounds.Min + bounds.Max) * 0.5f;
        return GetTileForPoint(center, tileSize, originX, originY);
    }

    public static Vector2 GetTileCenter(
        TileKey tile,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY)
    {
        ValidateTileSize(tileSize);

        float cx = originX + (tile.U + 0.5f) * tileSize;
        float cz = originY + (tile.V + 0.5f) * tileSize;
        return new Vector2(cx, cz);
    }

    //
    // WPQUAD root on one axis for absolute world center, same 128 m grid as GenTileIdSkate
    // (floor(world/extent)*extent + extent/2). Skate indexes cells with floor(worldX/width), not
    // floor((world-streamOrigin)/width), so stream-tile origins must not shift this snap (negative
    // tiles + non-zero OriginX used to desync bake from GetTileHandle). originAxis is ignored
    // (kept for a stable signature).
    //
    public static float GetWorldPainterQuadRootCenterAxis(
        float streamTileWorldCenterAxis,
        float originAxis,
        float worldPainterCellExtent = 128f)
    {
        _ = originAxis;
        return GetWorldPainterQuadRootCenterAxisAbsolute(streamTileWorldCenterAxis, worldPainterCellExtent);
    }

    // 128 m cell center on one axis (same as GenTileIdSkate): floor(worldAxis/extent)*extent + extent/2.
    public static float GetWorldPainterQuadRootCenterAxisAbsolute(
        float worldAxis,
        float worldPainterCellExtent = 128f)
    {
        if (worldPainterCellExtent <= 0f)
            throw new ArgumentOutOfRangeException(nameof(worldPainterCellExtent), "Cell extent must be > 0.");
        worldAxis = Float32Sanitize(worldAxis);
        worldPainterCellExtent = Float32Sanitize(worldPainterCellExtent);
        float half = worldPainterCellExtent * 0.5f;
        return MathF.Floor(worldAxis / worldPainterCellExtent) * worldPainterCellExtent + half;
    }

    //
    // Pegasus WPQUAD root center on one horizontal axis so the 128 m cell (+/-64 m) covers as much
    // of the stream footprint [smin, smax) (absolute world) as possible. Same cell indices as
    // GenTileIdSkate (not origin-shifted stream tiling). A 100 m tile can straddle two 128 m cells;
    // using only the tile midpoint (GetWorldPainterQuadRootCenterAxisAbsolute) can leave part of the
    // footprint outside the quad AABB, so DoQuadTreeLookup misses and ambience falls back.
    //
    public static float GetWorldPainterQuadRootCenterAxisForStreamBounds(
        float smin,
        float smax,
        float worldPainterCellExtent = 128f)
    {
        if (worldPainterCellExtent <= 0f)
            throw new ArgumentOutOfRangeException(nameof(worldPainterCellExtent), "Cell extent must be > 0.");
        if (!(smax > smin))
            throw new ArgumentOutOfRangeException(nameof(smax), "Stream bounds must have smax > smin.");
        smin = Float32Sanitize(smin);
        smax = Float32Sanitize(smax);
        worldPainterCellExtent = Float32Sanitize(worldPainterCellExtent);
        float half = worldPainterCellExtent * 0.5f;
        float mid = (smin + smax) * 0.5f;

        int kStart = (int)MathF.Floor(smin / worldPainterCellExtent);
        int kEnd = (int)MathF.Floor((smax - TileEpsilon) / worldPainterCellExtent);
        if (kEnd < kStart)
            kEnd = kStart;

        float bestCenter = GetWorldPainterQuadRootCenterAxisAbsolute(mid, worldPainterCellExtent);
        float bestLen = -1f;
        float bestDist = float.MaxValue;

        for (int k = kStart; k <= kEnd; k++)
        {
            float c = k * worldPainterCellExtent + half;
            float q0 = c - half;
            float q1 = c + half;
            float lo = MathF.Max(smin, q0);
            float hi = MathF.Min(smax, q1);
            float len = hi > lo ? hi - lo : 0f;
            float dist = MathF.Abs(c - mid);
            if (len > bestLen + 1e-4f
                || (MathF.Abs(len - bestLen) < 1e-4f && dist < bestDist - 1e-4f))
            {
                bestLen = len;
                bestDist = dist;
                bestCenter = c;
            }
        }

        return bestCenter;
    }

    //
    // WPQUAD root (horizontal X, horizontal Z stored as Y) for a stream tile.
    // GetWorldPainterQuadRootCenterAxisForStreamBounds per axis from GetTileBoundsXY.
    //
    public static Vector2 GetWorldPainterQuadRootCenter(
        TileKey tile,
        float streamTileSize,
        float originX,
        float originY,
        float worldPainterCellExtent = 128f)
    {
        var (minX, maxX, minZ, maxZ) = GetTileBoundsXY(tile, streamTileSize, originX, originY);
        float rx = GetWorldPainterQuadRootCenterAxisForStreamBounds(minX, maxX, worldPainterCellExtent);
        float rz = GetWorldPainterQuadRootCenterAxisForStreamBounds(minZ, maxZ, worldPainterCellExtent);
        return new Vector2(rx, rz);
    }

    //
    // WPQUAD root center from a combined XZ footprint (union of stream tiles). Use when several cSim
    // tiles register the same 128 m GenTileIdSkate cell: baking from the owner tile alone skewed the
    // quad center and mis-mapped paint keys for pedestrians in sibling tiles.
    //
    public static Vector2 GetWorldPainterQuadRootCenterForBounds(
        float minX,
        float maxX,
        float minZ,
        float maxZ,
        float worldPainterCellExtent = 128f)
    {
        float rx = GetWorldPainterQuadRootCenterAxisForStreamBounds(minX, maxX, worldPainterCellExtent);
        float rz = GetWorldPainterQuadRootCenterAxisForStreamBounds(minZ, maxZ, worldPainterCellExtent);
        return new Vector2(rx, rz);
    }

    //
    // Skate WorldPainter::LayerMan::GenTileId (default 128 m cells): iy*100000 + ix with
    // ix = floor(worldX/width), iy = floor(worldZ/width), packed as uint32 (unsigned wrap).
    // Horizontal plane is X/Z (same as GetTileForPoint using point.Z as the second axis).
    // GetTileHandle / mTileMap: documentation/WorldPainter/82382B50.
    //
    // Points on exact multiples of tileWidth sit on a tile-index seam (z==0 uses iy==0 while
    // z==-0.01 uses iy==-1). WorldPainter sampling should stay slightly inside stream AABB on those
    // edges so built WPQUAD keys match the tile owning the cSim folder. GetTileHandle keys off this
    // id (82382B50, 82384318); a sample resolving to a different id than the stream tile center bakes
    // the neighbor cell's paint into this folder's PSG (e.g. Downtown on the iy==0 row while the cSim
    // folder is iy==-1).
    //
    public static uint GenTileIdSkate(float worldX, float worldZ, float tileWidth = 128f)
    {
        if (tileWidth <= 0f)
            throw new ArgumentOutOfRangeException(nameof(tileWidth), "Tile width must be > 0.");
        worldX = Float32Sanitize(worldX);
        worldZ = Float32Sanitize(worldZ);
        tileWidth = Float32Sanitize(tileWidth);
        int ix = (int)MathF.Floor(worldX / tileWidth);
        int iy = (int)MathF.Floor(worldZ / tileWidth);
        long packed = (long)iy * 100_000L + ix;
        return unchecked((uint)packed);
    }

    // Inverse of GenTileIdSkate for packed uint32 keys (iy*100000 + ix as signed int).
    public static void DecodeGenTileIdSkate(uint cellId, out int ix, out int iy)
    {
        int s = unchecked((int)cellId);
        iy = s / 100_000;
        ix = s - iy * 100_000;
    }

    //
    // 128 m WPQUAD root center for the GenTileIdSkate cell (cell center, not union-of-footprint).
    // Use when union-bake (GetWorldPainterQuadRootCenterForBounds) re-hashes to a different id than
    // the stream tiles' wpTileId.
    //
    public static Vector2 GetWorldPainterQuadRootCenterForGenTileId(uint cellId, float worldPainterCellExtent = 128f)
    {
        if (worldPainterCellExtent <= 0f)
            throw new ArgumentOutOfRangeException(nameof(worldPainterCellExtent), "Cell extent must be > 0.");
        DecodeGenTileIdSkate(cellId, out int ix, out int iy);
        float half = worldPainterCellExtent * 0.5f;
        float cx = Float32Sanitize(ix * worldPainterCellExtent + half);
        float cz = Float32Sanitize(iy * worldPainterCellExtent + half);
        return new Vector2(cx, cz);
    }

    //
    // Round-trip through IEEE binary32 like AltiVec float lanes in WorldPainter::DoQuadTreeLookup
    // (documentation/WorldPainter/8238F988).
    //
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static float Float32Sanitize(float value) =>
        BitConverter.Int32BitsToSingle(BitConverter.SingleToInt32Bits(value));

    // Float32Sanitize after a double intermediate.
    public static float Float32Sanitize(double value) => Float32Sanitize((float)value);

    //
    // If (worldX, worldZ) would use a different GenTileIdSkate than the stream tile reference (e.g.
    // GetTileCenter), lerps toward (refX, refZ) until the id matches, else falls back to the reference.
    // Matches the engine rule that one cSim folder's WorldPainter asset is selected by GetTileHandle(pos)
    // for that tile's GenTileId.
    //
    public static void NudgeToSameGenTileIdAsReference(
        ref float worldX,
        ref float worldZ,
        float refX,
        float refZ,
        float tileWidth = 128f)
    {
        refX = Float32Sanitize(refX);
        refZ = Float32Sanitize(refZ);
        worldX = Float32Sanitize(worldX);
        worldZ = Float32Sanitize(worldZ);
        uint want = GenTileIdSkate(refX, refZ, tileWidth);
        if (GenTileIdSkate(worldX, worldZ, tileWidth) == want)
            return;

        float ax = worldX;
        float az = worldZ;
        for (int i = 0; i < 28; i++)
        {
            ax = Float32Sanitize(Float32Sanitize(ax + refX) * 0.5f);
            az = Float32Sanitize(Float32Sanitize(az + refZ) * 0.5f);
            if (GenTileIdSkate(ax, az, tileWidth) == want)
            {
                worldX = ax;
                worldZ = az;
                return;
            }
        }

        worldX = refX;
        worldZ = refZ;
    }

    public static string BuildFolderName(
        string prefix,
        TileKey tile,
        float tileSize = DefaultTileSize,
        float originX = DefaultOriginX,
        float originY = DefaultOriginY,
        string suffix = "high")
    {
        if (string.IsNullOrWhiteSpace(prefix))
            throw new ArgumentException("Tile folder prefix is required.", nameof(prefix));
        if (string.IsNullOrWhiteSpace(suffix))
            throw new ArgumentException("Tile folder suffix is required.", nameof(suffix));

        Vector2 center = GetTileCenter(tile, tileSize, originX, originY);
        string cx = FormatCoord(center.X);
        string cy = FormatCoord(center.Y);
        return $"{prefix}_{cx}_{cy}_{suffix}";
    }

    private static void ValidateTileSize(float tileSize)
    {
        if (tileSize <= 0f)
            throw new ArgumentOutOfRangeException(nameof(tileSize), "Tile size must be > 0.");
    }

    private static float SnapCoordToTileBoundary(float value, float tileSize, float origin)
    {
        float normalized = (value - origin) / tileSize;
        float nearest = MathF.Round(normalized);
        if (MathF.Abs(normalized - nearest) <= (BoundarySnapTolerance / tileSize))
            return origin + nearest * tileSize;
        return value;
    }

    private static string FormatCoord(float value)
    {
        // normalize tiny "-0" style values for clean folder names
        if (MathF.Abs(value) < 0.0001f)
            value = 0f;

        float rounded = MathF.Round(value);
        if (MathF.Abs(value - rounded) < 0.0001f)
            return ((int)rounded).ToString(CultureInfo.InvariantCulture);

        return value.ToString("0.###", CultureInfo.InvariantCulture);
    }
}
