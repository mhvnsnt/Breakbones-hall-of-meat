using System.Numerics;

namespace Arena.Glb;

// Flattened GLB mesh: unique world-space vertices + triangle indices.
public sealed record GlbFlattenResult(
    IReadOnlyList<Vector3> Vertices,
    IReadOnlyList<(int V0, int V1, int V2)> Faces,
    string MaterialName);

