namespace Arena.Collision.EdgeCodes;

// Edge code flags. RW clusteredmeshcluster.h:88-95.
public static class EdgeCodeConstants
{
    // Angle byte 26 (5 bits).
    public const int EdgeAngleZero = 0x1A;
    // Bit 5 - convex edge.
    public const int EdgeConvex = 0x20;
    // Bit 6 - disables vertex collision for smoothing.
    public const int EdgeVertexDisable = 0x40;
    // Bit 7 - unmatched edge.
    public const int EdgeUnmatched = 0x80;
}
