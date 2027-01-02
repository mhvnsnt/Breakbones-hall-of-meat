using System.Numerics;
using System.Threading;
using SharpGLTF.Schema2;
using GltfMesh = SharpGLTF.Schema2.Mesh;

namespace Arena.Glb;

//
// Flattens a GLB mesh for mesh PSG. First mesh, first primitive.
// Vertices emitted 1:1 with the GLB vertex buffer (no welding/merging).
// Node world transforms applied so tiling and bounds operate in world space.
//
public static class MeshVertexFlattener
{
    public sealed record Result(
        IReadOnlyList<Vector3> Positions,
        IReadOnlyList<Vector3> Normals,
        IReadOnlyList<Vector2> Uvs,
        IReadOnlyList<Vector2>? Uvs1,
        IReadOnlyList<int> Indices,
        string MaterialName,
        (Vector3 Min, Vector3 Max) Bounds);

    // First mesh, first primitive only. Used by single-GLB mesh PSG (e.g. MeshInputFromGlb).
    public static Result Flatten(string glbPath)
    {
        var model = ModelRoot.Load(glbPath);
        var list = FlattenAllInternal(model, enforceVertexLimit: true);
        return list[0];
    }

    private static IReadOnlyList<Result> FlattenAllInternal(
        ModelRoot model,
        bool enforceVertexLimit,
        CancellationToken cancellationToken = default)
    {
        if (model?.LogicalMeshes == null || model.LogicalMeshes.Count == 0)
            throw new InvalidOperationException("GLB has no meshes.");

        var list = new List<Result>();

        // every primitive: first from each node's mesh (with node transform), then any mesh no node references
        var nodesWithMeshes = model.LogicalNodes.Where(n => n.Mesh != null).ToList();
        var referencedMeshes = new HashSet<GltfMesh>(nodesWithMeshes.Select(n => n.Mesh!));

        foreach (var node in nodesWithMeshes)
        {
            cancellationToken.ThrowIfCancellationRequested();
            var mesh = node.Mesh!;
            for (int p = 0; p < mesh.Primitives.Count; p++)
            {
                cancellationToken.ThrowIfCancellationRequested();
                list.Add(FlattenPrimitiveWithWorldTransform(
                    mesh.Primitives[p],
                    node.WorldMatrix,
                    enforceVertexLimit,
                    cancellationToken));
            }
        }

        // orphan meshes (referenced by no node) so every triangle in the GLB is emitted
        foreach (var mesh in model.LogicalMeshes)
        {
            if (referencedMeshes.Contains(mesh))
                continue;
            cancellationToken.ThrowIfCancellationRequested();
            for (int p = 0; p < mesh.Primitives.Count; p++)
            {
                cancellationToken.ThrowIfCancellationRequested();
                list.Add(FlattenPrimitiveWithWorldTransform(
                    mesh.Primitives[p],
                    Matrix4x4.Identity,
                    enforceVertexLimit,
                    cancellationToken));
            }
        }

        if (list.Count == 0)
            throw new InvalidOperationException("GLB has no mesh primitives.");
        return list;
    }

    private const int MaxVerticesPerChunk = 65536;

    //
    // Splits into chunks if the primitive exceeds 65536 vertices.
    // One-mesh-per-primitive PSG with overflow staying in the same file.
    //
    public static IReadOnlyList<Result> ChunkResultIfOverflow(Result r)
    {
        if (r.Positions.Count <= MaxVerticesPerChunk)
            return new[] { r };
        return SplitByVertexBudget(r, MaxVerticesPerChunk);
    }

    //
    // Splits a Result into chunks within the vertex budget. Never splits a triangle across chunks.
    //
    public static IReadOnlyList<Result> SplitByVertexBudget(Result r, int maxVerticesPerChunk)
    {
        if (maxVerticesPerChunk <= 0)
            throw new ArgumentOutOfRangeException(nameof(maxVerticesPerChunk), "Vertex budget must be > 0.");
        if (r.Positions.Count <= maxVerticesPerChunk)
            return new[] { r };
        return SplitLargeResult(r, maxVerticesPerChunk);
    }

    //
    // Flattens all primitives; any over 65536 vertices is split into chunks.
    // One Result per mesh in the final PSG (per primitive, plus overflow splits).
    //
    public static IReadOnlyList<Result> FlattenAllWithOverflowSplits(string glbPath, CancellationToken cancellationToken = default)
    {
        var model = ModelRoot.Load(glbPath);
        return FlattenAllWithOverflowSplits(model, cancellationToken);
    }

    public static IReadOnlyList<Result> FlattenAllWithOverflowSplits(ModelRoot model, CancellationToken cancellationToken = default)
    {
        // oversized primitives expected here; split below
        var all = FlattenAllInternal(model, enforceVertexLimit: false, cancellationToken);
        var result = new List<Result>();
        foreach (var r in all)
        {
            cancellationToken.ThrowIfCancellationRequested();
            result.AddRange(ChunkResultIfOverflow(r));
        }
        return result;
    }

    //
    // Splits a Result over 65536 vertices into chunks by triangle batches.
    // Never splits a triangle across chunks; each chunk has valid indices and all triangles are included.
    //
    private static IReadOnlyList<Result> SplitLargeResult(Result r, int maxVerticesPerChunk)
    {
        var chunks = new List<Result>();
        // materialize inputs to arrays: Result buffers are always arrays (outPos.ToArray()),
        // so AsArray hits the zero-copy branch. Array indexing lets the JIT inline and hoist
        // bounds checks across the triangle loop (virtual IReadOnlyList indexer blocks that);
        // ~6M fewer virtual calls on a 1M-triangle pass. Arrays not spans: AddVertLocal below
        // captures them and a span (ref struct) can't cross a capture boundary.
        Vector3[] pos = AsArray(r.Positions);
        Vector3[] norm = AsArray(r.Normals);
        Vector2[] uv = AsArray(r.Uvs);
        Vector2[]? uv1 = r.Uvs1 != null ? AsArray(r.Uvs1) : null;
        int[] idx = AsArray(r.Indices);

        // preallocate to the chunk vertex budget so inner Add loops don't re-double the backing
        // array 16+ times per chunk. Index list worst case = whole input fits in one chunk.
        // Dictionary capacity hint avoids rebucketing near budget.
        int idxCount = idx.Length;
        int triCount = idxCount / 3;
        var outPos = new List<Vector3>(maxVerticesPerChunk);
        var outNorm = new List<Vector3>(maxVerticesPerChunk);
        var outUv = new List<Vector2>(maxVerticesPerChunk);
        var outUv1 = uv1 != null ? new List<Vector2>(maxVerticesPerChunk) : null;
        var outIdx = new List<int>(triCount * 3);
        var oldToNew = new Dictionary<int, int>(maxVerticesPerChunk);
        var min = new Vector3(float.MaxValue);
        var max = new Vector3(float.MinValue);

        // inlined emit/add: local methods over byref-captured locals synthesize a display
        // class + closure alloc per call. Inlining keeps everything on the stack.
        for (int i = 0; i < idxCount; i += 3)
        {
            int i0 = idx[i], i1 = idx[i + 1], i2 = idx[i + 2];
            // new verts this triangle adds (so a triangle never splits across chunks)
            int newVerts = (oldToNew.ContainsKey(i0) ? 0 : 1) + (oldToNew.ContainsKey(i1) ? 0 : 1) + (oldToNew.ContainsKey(i2) ? 0 : 1);
            if (outPos.Count + newVerts > maxVerticesPerChunk && outPos.Count != 0)
            {
                chunks.Add(new Result(
                    outPos.ToArray(),
                    outNorm.ToArray(),
                    outUv.ToArray(),
                    outUv1?.ToArray(),
                    outIdx.ToArray(),
                    r.MaterialName,
                    (min, max)));
                outPos.Clear();
                outNorm.Clear();
                outUv.Clear();
                outUv1?.Clear();
                outIdx.Clear();
                oldToNew.Clear();
                min = new Vector3(float.MaxValue);
                max = new Vector3(float.MinValue);
            }
            outIdx.Add(AddVertLocal(i0));
            outIdx.Add(AddVertLocal(i1));
            outIdx.Add(AddVertLocal(i2));
        }
        if (outPos.Count != 0)
        {
            chunks.Add(new Result(
                outPos.ToArray(),
                outNorm.ToArray(),
                outUv.ToArray(),
                outUv1?.ToArray(),
                outIdx.ToArray(),
                r.MaterialName,
                (min, max)));
        }
        return chunks;

        // captures only reference-type buffers, so no display-class alloc. Kept adjacent to the loop.
        int AddVertLocal(int vi)
        {
            if (oldToNew.TryGetValue(vi, out int n)) return n;
            n = outPos.Count;
            oldToNew[vi] = n;
            outPos.Add(pos[vi]);
            outNorm.Add(norm[vi]);
            outUv.Add(uv[vi]);
            if (outUv1 != null && uv1 != null && vi < uv1.Length)
                outUv1.Add(uv1[vi]);
            var p = pos[vi];
            min = Vector3.Min(min, p);
            max = Vector3.Max(max, p);
            return n;
        }
    }

    private static Result FlattenPrimitiveWithWorldTransform(
        MeshPrimitive prim,
        Matrix4x4 world,
        bool enforceVertexLimit,
        CancellationToken cancellationToken = default)
    {
        if (prim.DrawPrimitiveType != PrimitiveType.TRIANGLES)
            throw new InvalidOperationException("Mesh must use TRIANGLES.");

        var positions = prim.GetVertexAccessor("POSITION")?.AsVector3Array().ToArray()
            ?? throw new InvalidOperationException("Mesh has no POSITION.");
        var normals = prim.GetVertexAccessor("NORMAL")?.AsVector3Array().ToArray();

        // BlenRose assigns UVs per texture channel via UV Map nodes; each glTF material channel can
        // reference a specific TEXCOORD_n via texCoord. Our packed layout has two UV streams:
        // TEX0 = BaseColor (diffuse) texCoord if present else TEXCOORD_0
        // TEX1 = Emissive/Occlusion (lightmap) texCoord if present else TEXCOORD_1 (or TEX0 fallback)
        int diffuseUvIndex = TryGetMaterialChannelTexCoordIndex(prim.Material, "BaseColor") ?? 0;
        int lightmapUvIndex =
            TryGetMaterialChannelTexCoordIndex(prim.Material, "Emissive") ??
            TryGetMaterialChannelTexCoordIndex(prim.Material, "Occlusion") ??
            1;

        Vector2[]? TryReadUvSet(int uvIndex)
        {
            // glTF UVs: TEXCOORD_0, TEXCOORD_1, ...
            var arr = prim.GetVertexAccessor($"TEXCOORD_{uvIndex}")?.AsVector2Array().ToArray();
            if (arr == null || arr.Length < positions.Length)
                return null;
            return arr;
        }

        var uvs = TryReadUvSet(diffuseUvIndex);
        var uvs1 = TryReadUvSet(lightmapUvIndex);

        // manual fill, not LINQ Select(i => (int)i).ToArray() (enumerator + per-element box);
        // one right-sized alloc + tight loop
        int[] indices;
        var idxAccessor = prim.GetIndexAccessor();
        if (idxAccessor != null)
        {
            var src = idxAccessor.AsIndicesArray();
            indices = new int[src.Count];
            for (int i = 0; i < indices.Length; i++) indices[i] = (int)src[i];
        }
        else
        {
            // 0..N-1 fill, not Enumerable.Range.ToArray (extra LINQ pipeline alloc)
            indices = new int[positions.Length];
            for (int i = 0; i < indices.Length; i++) indices[i] = i;
        }

        if (world.GetDeterminant() < 0f)
        {
            for (int i = 0; i + 2 < indices.Length; i += 3)
            {
                (indices[i + 1], indices[i + 2]) = (indices[i + 2], indices[i + 1]);
            }
        }

        if (normals == null || normals.Length < positions.Length)
            normals = GenerateDefaultNormals(positions, indices);
        if (uvs == null || uvs.Length < positions.Length)
            // CLR zero-inits new arrays; Vector2 default is (0,0)
            uvs = new Vector2[positions.Length];
        if (uvs1 == null || uvs1.Length < positions.Length)
            uvs1 = null;

        // 1:1 emission, no welding. Each GLB vertex slot -> one output vertex in world space.
        // Input indices already reference these slots so they pass through unchanged (modulo the
        // winding flip above for negative-determinant transforms).
        int posCount = positions.Length;
        int idxCount = indices.Length;
        var outPos = new List<Vector3>(posCount);
        var outNorm = new List<Vector3>(posCount);
        var outUv = new List<Vector2>(posCount);
        var outUv1 = uvs1 != null ? new List<Vector2>(posCount) : null;

        for (int vi = 0; vi < posCount; vi++)
        {
            if ((vi & 0xFFF) == 0)
                cancellationToken.ThrowIfCancellationRequested();

            var p = positions[vi];
            var n = normals != null && vi < normals.Length ? normals[vi] : Vector3.UnitY;
            var u = uvs != null && vi < uvs.Length ? uvs[vi] : Vector2.Zero;
            outPos.Add(Vector3.Transform(p, world));
            outNorm.Add(Vector3.Normalize(TransformNormal(n, world)));
            outUv.Add(u);
            if (outUv1 != null && uvs1 != null)
                outUv1.Add(vi < uvs1.Length ? uvs1[vi] : u);
        }

        var outIdx = new List<int>(idxCount);
        for (int i = 0; i < indices.Length; i++) outIdx.Add(indices[i]);

        if (enforceVertexLimit && outPos.Count > MaxVerticesPerChunk)
            throw new InvalidOperationException($"Mesh has {outPos.Count} vertices; PSG uint16 indices support max 65536. Consider simplifying the mesh.");

        var min = new Vector3(float.MaxValue);
        var max = new Vector3(float.MinValue);
        foreach (var p in outPos)
        {
            min = Vector3.Min(min, p);
            max = Vector3.Max(max, p);
        }

        string matName = prim.Material?.Name ?? "DefaultMaterial";
        return new Result(outPos, outNorm, outUv, outUv1, outIdx, matName, (min, max));
    }

    private static int? TryGetMaterialChannelTexCoordIndex(Material? material, string glbChannelName)
    {
        if (material == null) return null;
        object? channel = material.FindChannel(glbChannelName);
        if (channel == null) return null;

        // SharpGLTF stores texCoord index on the channel's texture info, not the Texture. Reflect
        // so we don't hard-depend on one SharpGLTF API shape.
        // property names vary by version: TextureCoordinate, TexCoord, TexCoordIndex
        var t = channel.GetType();
        foreach (var propName in new[] { "TextureCoordinate", "TexCoord", "TexCoordIndex" })
        {
            var p = t.GetProperty(propName);
            if (p == null) continue;
            try
            {
                var v = p.GetValue(channel);
                if (v is int i) return i;
                if (v is byte b) return b;
                if (v is short s) return s;
            }
            catch
            {
                // keep trying
            }
        }

        // some SharpGLTF versions expose the texture info object, which holds TexCoord
        var textureInfoProp = t.GetProperty("TextureInfo") ?? t.GetProperty("Texture");
        if (textureInfoProp != null)
        {
            try
            {
                var ti = textureInfoProp.GetValue(channel);
                if (ti != null)
                {
                    var tiType = ti.GetType();
                    var p = tiType.GetProperty("TexCoord") ?? tiType.GetProperty("TextureCoordinate") ?? tiType.GetProperty("TexCoordIndex");
                    if (p != null)
                    {
                        var v = p.GetValue(ti);
                        if (v is int i) return i;
                        if (v is byte b) return b;
                        if (v is short s) return s;
                    }
                }
            }
            catch
            {
                // ignore
            }
        }

        return null;
    }

    //
    // Underlying T[] when the IReadOnlyList is array-backed (the common case; Result buffers
    // are built via outPos.ToArray()), else materializes a copy. Lets hot triangle loops use
    // array indexers (JIT-inlinable) instead of the virtual IReadOnlyList indexer.
    //
    private static T[] AsArray<T>(IReadOnlyList<T> list)
    {
        if (list is T[] arr) return arr;
        var copy = new T[list.Count];
        if (list is List<T> l)
            l.CopyTo(copy);
        else
            for (int i = 0; i < copy.Length; i++) copy[i] = list[i];
        return copy;
    }

private static Vector3[] GenerateDefaultNormals(Vector3[] positions, int[] indices)
    {
        var normals = new Vector3[positions.Length];
        for (int i = 0; i < indices.Length; i += 3)
        {
            int i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
            var p0 = positions[i0]; var p1 = positions[i1]; var p2 = positions[i2];
            var n = Vector3.Normalize(Vector3.Cross(p1 - p0, p2 - p0));
            normals[i0] += n;
            normals[i1] += n;
            normals[i2] += n;
        }
        for (int i = 0; i < normals.Length; i++)
        {
            if (normals[i].LengthSquared() > 1e-9f)
                normals[i] = Vector3.Normalize(normals[i]);
            else
                normals[i] = Vector3.UnitY;
        }
        return normals;
    }

    private static Vector3 TransformNormal(Vector3 n, Matrix4x4 world)
    {
        return Vector3.Normalize(new Vector3(
            n.X * world.M11 + n.Y * world.M21 + n.Z * world.M31,
            n.X * world.M12 + n.Y * world.M22 + n.Z * world.M32,
            n.X * world.M13 + n.Y * world.M23 + n.Z * world.M33));
    }

}
