namespace Arena.Collision.Compression;

// Vertex compression mode + constants. Matches RenderWare VERTICES_* and granularity tolerance.
public static class CompressionConstants
{
    public const byte VerticesUncompressed = 0;
    public const byte Vertices16BitCompressed = 1;
    public const byte Vertices32BitCompressed = 2;

    // granularityTolerance in VertexCompression::DetermineCompressionModeAndOffsetForRange (vertexcompression.cpp:56)
    public const int GranularityTolerance = 65534;
}
