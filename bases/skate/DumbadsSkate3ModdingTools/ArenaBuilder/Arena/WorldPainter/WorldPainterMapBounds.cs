namespace Arena.WorldPainter;

//
// Aligns editor / top-down map half-extents to Skate WorldPainter::LayerMan registration cells (128 m grid on X / Z)
// without moving the map center. Works for any asymmetric centerX/centerY from BlenRose schema v2 JSON.
//
public static class WorldPainterMapBounds
{
    // Default horizontal cell size for GenTile / LayerMan alignment (meters).
    public const double DefaultAlignmentCellMeters = 128.0;

    //
    // Grows halfX / halfY so the map edges lie on the cellMeters grid
    // while keeping centerX and centerY fixed (usually 0, 0 from BlenRose top-down).
    //
    public static void ExpandToAlignedTileFootprint(
        ref double centerX,
        ref double centerY,
        ref double halfX,
        ref double halfY,
        double cellMeters = DefaultAlignmentCellMeters)
    {
        if (cellMeters <= 0)
            throw new ArgumentOutOfRangeException(nameof(cellMeters), "Cell size must be > 0.");
        if (halfX <= 0 || halfY <= 0)
            throw new ArgumentOutOfRangeException(nameof(halfX), "Half extents must be > 0.");

        double minX = centerX - halfX;
        double maxX = centerX + halfX;
        double minY = centerY - halfY;
        double maxY = centerY + halfY;

        double gridMinX = Math.Floor(minX / cellMeters) * cellMeters;
        double gridMaxX = Math.Ceiling(maxX / cellMeters) * cellMeters;
        double gridMinY = Math.Floor(minY / cellMeters) * cellMeters;
        double gridMaxY = Math.Ceiling(maxY / cellMeters) * cellMeters;

        double needHalfX = Math.Max(centerX - gridMinX, gridMaxX - centerX);
        double needHalfY = Math.Max(centerY - gridMinY, gridMaxY - centerY);
        if (needHalfX <= 0 || needHalfY <= 0)
            throw new InvalidOperationException("Aligned half extents computed non-positive; check map center and half extents.");

        halfX = needHalfX;
        halfY = needHalfY;
    }
}
