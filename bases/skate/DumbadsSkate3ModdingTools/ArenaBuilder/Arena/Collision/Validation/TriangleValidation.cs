using System.Numerics;

namespace Arena.Collision.Validation;

// Triangle validity check. RW TriangleValidator::IsTriangleValid (trianglevalidator.cpp 37-53),
// lengthSquared > rwpmath::MINIMUM_RECIPROCAL; EA headers aren't in this repo, value = EA/physics 1e-10f.
// Batch pass ClusteredMeshBuilderMethods::ValidateTriangles (rwcclusteredmeshbuildermethods.cpp 100-141) marks
// degenerates disabled but keeps list size; we filter them out instead (Skate simplified mesh list). py port 2320-2390.
public static class TriangleValidation
{
    // rwpmath::MINIMUM_RECIPROCAL from trianglevalidator.cpp (float compare on MagnitudeSquared(cross)).
    public const float MinimumReciprocal = 1e-10f;

    public readonly record struct ValidatedTriangle(int V0, int V1, int V2, int OriginalIndex);

    // True if triangle area is above tolerance (same cross-product squared-length test as RW).
    public static bool IsTriangleValid(Vector3 v0, Vector3 v1, Vector3 v2)
    {
        var normal = Vector3.Cross(v1 - v0, v2 - v0);
        float lengthSquared = normal.LengthSquared();
        return lengthSquared > MinimumReciprocal;
    }

    // Drop degenerate triangles. Empty tris yields empty list; throws if every triangle is degenerate.
    public static IReadOnlyList<(int V0, int V1, int V2)> ValidateTriangles(IReadOnlyList<Vector3> verts, IReadOnlyList<(int V0, int V1, int V2)> tris)
    {
        var validated = ValidateTrianglesWithOriginalIndices(verts, tris);
        return validated.Select(t => (t.V0, t.V1, t.V2)).ToList();
    }

    // Drop degenerate triangles, keeping original indices so per-face metadata (surface IDs) stays aligned.
    public static IReadOnlyList<ValidatedTriangle> ValidateTrianglesWithOriginalIndices(
        IReadOnlyList<Vector3> verts,
        IReadOnlyList<(int V0, int V1, int V2)> tris)
    {
        if (tris.Count == 0)
            return Array.Empty<ValidatedTriangle>();

        var valid = new List<ValidatedTriangle>(tris.Count);
        int vertCount = verts.Count;
        for (int i = 0; i < tris.Count; i++)
        {
            var (v0Idx, v1Idx, v2Idx) = tris[i];
            if ((uint)v0Idx >= (uint)vertCount || (uint)v1Idx >= (uint)vertCount || (uint)v2Idx >= (uint)vertCount)
            {
                throw new ArgumentOutOfRangeException(
                    nameof(tris),
                    $"Triangle {i} vertex index out of range: ({v0Idx},{v1Idx},{v2Idx}) with vertex count {vertCount}.");
            }

            if (IsTriangleValid(verts[v0Idx], verts[v1Idx], verts[v2Idx]))
                valid.Add(new ValidatedTriangle(v0Idx, v1Idx, v2Idx, i));
        }

        if (valid.Count == 0)
            throw new InvalidOperationException("All triangles are degenerate. Check mesh geometry.");

        return valid;
    }
}
