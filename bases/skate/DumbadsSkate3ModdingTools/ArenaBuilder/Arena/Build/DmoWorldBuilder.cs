using System.Numerics;
using Arena.Collision;
using Arena.Pegasus.Mesh;
using Arena.Format;
using Arena.Platforms.Xbox.Rx2;
using Arena.Mesh;

namespace Arena.Build;

//
// End-to-end bring-up: builds a flat ground world with a single DMO cube placed on it, emitting the
// same file shapes the tile pipeline produces so it drops into a DIST. Two artifacts:
// - cSim_Global\<hash>.rx2   -  the cube DMO model (mesh + collision + grab + physics), via DmoModelBuilder.
// - cSim_Global\<hash>.rx2   -  the world sim: flat plane collision + a DMOData census placing the cube
// by its asset GUID (via WorldSimDmoComposer).
// The cube's asset GUID from the first flows into the census of the second (the placement link).
//
public static class DmoWorldBuilder
{
    public sealed record Output(string CubeRx2Path, string WorldRx2Path, ulong CubeAssetGuid);

    // Build the cube DMO + flat plane world into cSimGlobalDir.
    public static Output BuildFlatWorldWithCube(
        string cSimGlobalDir,
        ArenaPlatform platform = ArenaPlatform.Xbox360,
        Vector3? cubeCenter = null, float cubeHalf = 0.5f, float planeHalf = 50f)
    {
        Directory.CreateDirectory(cSimGlobalDir);
        Vector3 center = cubeCenter ?? new Vector3(0f, cubeHalf, 0f); // sit the cube on the plane
        var half = new Vector3(cubeHalf);

        //  1) cube DMO model 
        IMeshPsgInput cubeMesh = new CubeMesh(center, half, "cube");
        ICollisionInput cubeCol = DmoPrimitives.Cube(center, half, "cube");
        var dmo = DmoModelBuilder.Build(cubeMesh, cubeCol, "cube");
        string cubePath = Path.Combine(cSimGlobalDir, "dmo_cube_" + dmo.AssetGuid.ToString("x16") + ".rx2");
        using (var fs = File.Create(cubePath))
            DmoRX2Composer.Write(dmo.Spec, fs, cubePath);

        //  2) flat plane world sim + census placing the cube 
        ICollisionInput plane = DmoPrimitives.GroundPlane(planeHalf);
        // Model is recentered to origin by DmoModelBuilder; the census transform re-applies the authored
        // world position (dmo.PlacementOffset), so the cube sits exactly where it was authored.
        var placement = new WorldSimDmoComposer.Placement(
            AssetGuid: dmo.AssetGuid,
            Transform: Translate(dmo.PlacementOffset),
            BBoxMin: dmo.PlacementOffset + dmo.BBoxMin, BBoxMax: dmo.PlacementOffset + dmo.BBoxMax,
            Name: "cube");
        ArenaSpec? world = WorldSimDmoComposer.Compose(plane, new[] { placement });
        if (world == null) throw new InvalidOperationException("world plane produced no collision");
        string worldPath = Path.Combine(cSimGlobalDir, "worldsim_flatplane.rx2");
        using (var fs = File.Create(worldPath))
            GeneralArenaBuilder.Write(world, fs, platform, worldPath);

        return new Output(cubePath, worldPath, dmo.AssetGuid);
    }

    private static Matrix4x4 Translate(Vector3 t)
    {
        var m = Matrix4x4.Identity; m.M41 = t.X; m.M42 = t.Y; m.M43 = t.Z; return m;
    }

    // A real 24-vertex / 36-index cube packed to the stock 32-byte static-mesh stride.
    private sealed class CubeMesh : IMeshPsgInput
    {
        private readonly (float, float, float) _min, _max;
        public CubeMesh(Vector3 c, Vector3 h, string name)
        {
            _min = (c.X - h.X, c.Y - h.Y, c.Z - h.Z);
            _max = (c.X + h.X, c.Y + h.Y, c.Z + h.Z);
            Parts = new[] { new MeshPart(BuildVerts(c, h), BuildIndices(), 0) };
            InstanceDisplayName = name;
        }

        public (float X, float Y, float Z) BoundsMin => _min;
        public (float X, float Y, float Z) BoundsMax => _max;
        public IReadOnlyList<MeshPart> Parts { get; }
        public string MaterialName => "dmo_cube";
        public RenderMaterialDataBuilder.MaterialTextureOverrides? TextureChannelOverrides => null;
        public string? InstanceDisplayName { get; }

        private static readonly (Vector3 N, Vector3 U, Vector3 V)[] Faces =
        {
            (new(1,0,0), new(0,0,1), new(0,1,0)), (new(-1,0,0), new(0,0,-1), new(0,1,0)),
            (new(0,1,0), new(1,0,0), new(0,0,1)), (new(0,-1,0), new(1,0,0), new(0,0,-1)),
            (new(0,0,1), new(-1,0,0), new(0,1,0)), (new(0,0,-1), new(1,0,0), new(0,1,0)),
        };

        private static byte[] BuildVerts(Vector3 c, Vector3 h)
        {
            var buf = new byte[24 * MeshVertexPacker.Stride];
            int vi = 0;
            foreach (var (n, u, v) in Faces)
            {
                Vector3 fc = c + n * h; // face center
                Vector3 hu = u * h, hv = v * h;
                var corners = new[] { fc - hu - hv, fc + hu - hv, fc + hu + hv, fc - hu + hv };
                var uvs = new[] { new Vector2(0, 0), new Vector2(1, 0), new Vector2(1, 1), new Vector2(0, 1) };
                for (int k = 0; k < 4; k++)
                {
                    MeshVertexPacker.PackVertex(
                        buf.AsSpan(vi * MeshVertexPacker.Stride, MeshVertexPacker.Stride),
                        corners[k], uvs[k], uvs[k], n, u);
                    vi++;
                }
            }
            return buf;
        }

        private static byte[] BuildIndices()
        {
            var idx = new ushort[36];
            for (int f = 0; f < 6; f++)
            {
                int b = f * 4, o = f * 6;
                idx[o + 0] = (ushort)(b + 0); idx[o + 1] = (ushort)(b + 1); idx[o + 2] = (ushort)(b + 2);
                idx[o + 3] = (ushort)(b + 0); idx[o + 4] = (ushort)(b + 2); idx[o + 5] = (ushort)(b + 3);
            }
            var bytes = new byte[72];
            for (int i = 0; i < 36; i++)
                System.Buffers.Binary.BinaryPrimitives.WriteUInt16BigEndian(bytes.AsSpan(i * 2, 2), idx[i]);
            return bytes;
        }
    }
}
