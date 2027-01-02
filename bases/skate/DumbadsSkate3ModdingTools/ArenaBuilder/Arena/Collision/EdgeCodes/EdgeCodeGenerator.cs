namespace Arena.Collision.EdgeCodes;

// Per-triangle edge codes from neighbor/cosine data. edgecodegenerator.cpp:36-119.
public static class EdgeCodeGenerator
{
    // Default m_edgeCosConcaveAngleTolerance in rwcclusteredmeshbuilder.cpp ctor.
    private const float MinConcaveEdgeCosine = -1f;

    // (e0, e1, e2) per triangle. Caller copies to clusters.
    public static (int E0, int E1, int E2)[] GenerateEdgeCodes(
        int numTris,
        int?[][] triangleNeighbors,
        float[][] triangleEdgeCosines)
    {
        var result = new (int, int, int)[numTris];
        float cappedMinConcave = System.Math.Clamp(MinConcaveEdgeCosine, -1f, 1f);
        float concaveThreshold = 2f - cappedMinConcave;
        for (int triId = 0; triId < numTris; triId++)
        {
            var codes = new int[3];
            for (int edgeIdx = 0; edgeIdx < 3; edgeIdx++)
            {
                bool matched = triangleNeighbors[triId][edgeIdx].HasValue;
                float extended = triangleEdgeCosines[triId][edgeIdx];

                float angleExtended = (!matched && extended < 0f) ? 1f : extended;
                int code = EdgeCosineToAngleByte.Execute(angleExtended);
                if (extended < 1.0f) code |= EdgeCodeConstants.EdgeConvex;
                if (extended > concaveThreshold) code = EdgeCodeConstants.EdgeAngleZero;
                if (!matched) code |= EdgeCodeConstants.EdgeUnmatched;
                codes[edgeIdx] = code;
            }
            result[triId] = (codes[0], codes[1], codes[2]);
        }
        return result;
    }
}
