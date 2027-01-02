using SharpGLTF.Schema2;
using System.Numerics;
using System.Runtime.CompilerServices;

namespace Arena.Glb;

//
// Flattens a GLB scene into a per-node-welded vertex list + triangle indices.
// Blender's collision exporter keys on mesh vertex identity, not "positions within epsilon",
// so we weld only within a single node's mesh (across its primitives), never across nodes/objects.
//
public static class GlbMeshFlattener
{
    // Load and flatten a GLB from disk.
    public static GlbFlattenResult Flatten(string glbPath, CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(glbPath))
            throw new ArgumentException("GLB path is required.", nameof(glbPath));

        var model = ModelRoot.Load(glbPath);
        return Flatten(model, cancellationToken);
    }

    // Flatten an already-loaded model.
    public static GlbFlattenResult Flatten(ModelRoot model, CancellationToken cancellationToken = default)
    {
        if (model == null) throw new ArgumentNullException(nameof(model));

        var verts = new List<Vector3>();
        var faces = new List<(int, int, int)>();
        string materialName = model.LogicalMaterials.FirstOrDefault()?.Name ?? "UNKNOWN";

        foreach (var scene in model.LogicalScenes)
        {
            cancellationToken.ThrowIfCancellationRequested();
            foreach (var node in scene.VisualChildren)
                FlattenNode(node, ref materialName, verts, faces, cancellationToken);
        }

        if (verts.Count == 0 || faces.Count == 0)
            throw new InvalidOperationException("GLB contained no triangles.");

        return new GlbFlattenResult(verts, faces, materialName);
    }

    private static void FlattenNode(
        Node node,
        ref string materialName,
        List<Vector3> verts,
        List<(int, int, int)> faces,
        CancellationToken cancellationToken)
    {
        var world = node.WorldMatrix;
        // negative signed volume of transformed basis = reflection; flip winding to keep face orientation
        var bx = Vector3.TransformNormal(Vector3.UnitX, world);
        var by = Vector3.TransformNormal(Vector3.UnitY, world);
        var bz = Vector3.TransformNormal(Vector3.UnitZ, world);
        bool mirroredTransform = Vector3.Dot(Vector3.Cross(bx, by), bz) < 0f;
        if (node.Mesh != null)
        {
            // de-dupe only within this node, across its primitives (matches Blender vertex identity, not global welding)
            var localVertexMap = new Dictionary<AccessorIndexKey, int>(capacity: 4096);

            foreach (var prim in node.Mesh.Primitives)
            {
                // triangles only (Blender GLB export)
                if (prim.DrawPrimitiveType != PrimitiveType.TRIANGLES)
                    continue;

                if (prim.Material != null && !string.IsNullOrWhiteSpace(prim.Material.Name))
                    materialName = prim.Material.Name;

                var pos = prim.GetVertexAccessor("POSITION");
                if (pos == null) continue;
                var posArr = pos.AsVector3Array();

                var idx = prim.GetIndexAccessor();
                if (idx == null) continue;
                var indices = idx.AsIndicesArray().ToArray();
                if (indices.Length % 3 != 0) continue;

                for (int i = 0; i + 2 < indices.Length; i += 3)
                {
                    cancellationToken.ThrowIfCancellationRequested();
                    int i0 = GetOrAddVertex(posArr, indices[i], pos, world, verts, localVertexMap);
                    int i1 = GetOrAddVertex(posArr, indices[i + 1], pos, world, verts, localVertexMap);
                    int i2 = GetOrAddVertex(posArr, indices[i + 2], pos, world, verts, localVertexMap);
                    faces.Add(mirroredTransform ? (i0, i2, i1) : (i0, i1, i2));
                }
            }
        }

        foreach (var child in node.VisualChildren)
        {
            cancellationToken.ThrowIfCancellationRequested();
            FlattenNode(child, ref materialName, verts, faces, cancellationToken);
        }
    }

    private static int GetOrAddVertex(
        IList<Vector3> posArr,
        long index,
        Accessor posAccessor,
        Matrix4x4 world,
        List<Vector3> verts,
        Dictionary<AccessorIndexKey, int> localVertexMap)
    {
        int i = checked((int)index);
        var key = new AccessorIndexKey(posAccessor, i);
        if (localVertexMap.TryGetValue(key, out int existing))
            return existing;

        var p = posArr[i];
        var tp = Vector3.Transform(p, world);
        int newIndex = verts.Count;
        verts.Add(tp);
        localVertexMap[key] = newIndex;
        return newIndex;
    }

    private readonly record struct AccessorIndexKey(Accessor Accessor, int Index)
    {
        public bool Equals(AccessorIndexKey other)
            => ReferenceEquals(Accessor, other.Accessor) && Index == other.Index;

        public override int GetHashCode()
            => HashCode.Combine(RuntimeHelpers.GetHashCode(Accessor), Index);
    }
}

