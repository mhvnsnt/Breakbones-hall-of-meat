namespace Arena.Collision;

//
// Collision mesh input. Implemented by the Blender add-on or other hosts; Arena.Collision consumes this
// interface only (no Blender dependency).
//
public interface ICollisionInput
{
    // Vertex positions (X, Y, Z).
    IReadOnlyList<System.Numerics.Vector3> Vertices { get; }

    // Triangles as (vertex index 0, 1, 2).
    IReadOnlyList<(int V0, int V1, int V2)> Faces { get; }

    // Optional spline curves (each curve is a list of points).
    IReadOnlyList<IReadOnlyList<System.Numerics.Vector3>>? Splines { get; }

    // Axis-aligned bounding box (min, max) of the mesh.
    (System.Numerics.Vector3 Min, System.Numerics.Vector3 Max) Bounds { get; }

    //
    // Optional namespace used when computing the instance GUID (e.g. GLB path or output path).
    // When set, copy-pasted geometry in different GLBs gets different GUIDs and avoids collision.
    // When null, GUID is derived only from bounds + vertex count (legacy behavior).
    //
    string? InstanceGuidNamespace { get; }

    //
    // Optional display name for the instance (e.g. GLB filename stem). Used in the InstanceData component string
    // so each file gets a unique label: [0x{guid}]_Blender_Export_Collision_{InstanceDisplayName}.
    // When null, component string uses only the default suffix (not unique per file).
    //
    string? InstanceDisplayName { get; }
}
