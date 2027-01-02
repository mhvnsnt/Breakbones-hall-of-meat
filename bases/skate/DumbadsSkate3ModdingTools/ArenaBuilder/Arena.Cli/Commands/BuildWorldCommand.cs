using System.Globalization;
using System.Numerics;
using Arena.Build;
using Arena.Pegasus.Collision;
using Arena.Format;
using Arena.Glb;
using Arena.Scene;
using Arena.Dlc;
using Arena.Dlc.Outputs;
using SharpGLTF.Geometry;
using SharpGLTF.Geometry.VertexTypes;
using SharpGLTF.Materials;
using SharpGLTF.Memory;
using SharpGLTF.Scenes;
using SixLabors.ImageSharp;
using SixLabors.ImageSharp.PixelFormats;

namespace Arena.Cli.Commands;

/// <summary>
/// `build world` — the generalized Blender-export → deployable-DLC pipeline (was <c>FlatWorldBuild</c>,
/// de-hardcoded from FlatCubeWorld).
///
/// Primary path: <c>build world --scene &lt;blenderExportFolder&gt; --name &lt;MapName&gt; --out &lt;dir&gt;</c>.
/// The scene folder is a Blender export (scene.glb + blenrose_materials.json + splines.json + any
/// <c>DMO_*.glb</c> placed dropper objects); the same TileBuildPipeline → DistPackRunner pipeline the
/// WinForms "Build DIST" button drives produces a packed Xbox360 DIST, and <c>--big</c> wraps it straight
/// into the final deployable <c>&lt;slug&gt;_00000000.big</c> in one call.
///
/// <c>--flat</c> keeps the built-in flat-plane (+ optional cube/DMO) test-world generator for smoke tests.
/// </summary>
internal static class BuildWorldCommand
{
    public static int Run(string[] args)
    {
        string? Arg(string k) { int i = Array.IndexOf(args, k); return i >= 0 && i + 1 < args.Length ? args[i + 1] : null; }
        bool Flag(string k) => Array.IndexOf(args, k) >= 0;
        static float Fl(string? s, float d) =>
            s != null && float.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out var v) ? v : d;
        void Log(string m) => Console.WriteLine(m);

        // ── Utility sub-modes (unchanged from FlatWorldBuild) ─────────────────────────────────────────
        // --nativepack <dir> [--label Pres] [--prefix cPres_]: native StreamFilePacker over a folder of rx2.
        string? nativePack = Arg("--nativepack");
        if (nativePack != null)
        {
            string label = Arg("--label") ?? "Pres";
            string prefix = Arg("--prefix") ?? "cPres_";
            Arena.StreamFilePacker.PackType(Path.GetFullPath(nativePack), label, prefix, Log);
            return 0;
        }

        string mapName = Arg("--name") ?? "";
        if (mapName.StartsWith("DIST_", StringComparison.OrdinalIgnoreCase)) mapName = mapName.Substring(5);
        string outDir = Arg("--out") ?? Path.Combine(Path.GetTempPath(), "ArenaWorldBuild");

        // DONOTREMOVE (Stream File Tool.exe + engine cpres/ctex templates). Required for the Xbox pack step.
        string donotRemove = Path.GetFullPath(Arg("--donotremove")
            ?? Path.Combine(AppContext.BaseDirectory, "DONOTREMOVE"));

        // --repackbank <bankDir>: repack a DMO bank folder (<bankDir>/cPres_Global of rx2 members) and exit.
        string? repackBank = Arg("--repackbank");
        if (repackBank != null)
        {
            if (!ResolveStreamTool(donotRemove, out string st0, Log)) return 2;
            string bd = Path.GetFullPath(repackBank);
            if (!Directory.Exists(Path.Combine(bd, "cPres_Global")))
            {
                Console.Error.WriteLine($"--repackbank: {bd}\\cPres_Global not found (needs a folder of rx2 members).");
                return 2;
            }
            Log($"[repackbank] PackDmoBank on {bd}");
            DistPackRunner.PackDmoBank(bd, donotRemove, st0, ArenaPlatform.Xbox360, Log);
            Log("[repackbank] DONE.");
            return 0;
        }

        // ── World build ──────────────────────────────────────────────────────────────────────────────
        bool flat = Flag("--flat");
        string? sceneFolder = Arg("--scene") ?? Arg("--scenefolder");
        if (sceneFolder == null && !flat)
        {
            Console.Error.WriteLine(
                "usage: build world --scene <blender export folder> --name <MapName> --out <dir>\n" +
                "                   [--platform xbox] [--nopack] [--big [--spawn x,y,z] [--locator <name>] [--category Maps]]\n" +
                "                   [--donotremove <dir>] [--nocensus] [--bare] [--dmostatic | --dmomass <kg>]\n" +
                "                   [--dmocolliderres N (default 20 = multibox; 0 = single AABB)]\n" +
                "       build world --flat --name <MapName> --out <dir> [--planehalf 150] [--cubehalf 0.5]\n" +
                "                   [--dmoglb <path>] [--nocube] [--planetilt 0] [--spawn x,y,z]\n" +
                "\n" +
                "The scene folder is a Blender export: scene.glb + blenrose_materials.json + splines.json + any DMO_*.glb.");
            return 2;
        }
        if (string.IsNullOrWhiteSpace(mapName))
        {
            Console.Error.WriteLine("build world: --name <MapName> is required.");
            return 2;
        }
        Directory.CreateDirectory(outDir);

        string inputFolder;
        List<string> glbList;
        if (sceneFolder != null)
        {
            inputFolder = Path.GetFullPath(sceneFolder);
            if (!Directory.Exists(inputFolder))
            {
                Console.Error.WriteLine($"scene folder not found: {inputFolder}");
                return 2;
            }
            glbList = Directory.GetFiles(inputFolder, "*.glb").ToList();
            if (glbList.Count == 0)
            {
                Console.Error.WriteLine($"scene folder has no .glb: {inputFolder}");
                return 2;
            }
            Log($"[world] scene folder: {inputFolder} — {glbList.Count} glb: {string.Join(", ", glbList.Select(Path.GetFileName))}");
        }
        else
        {
            // --flat test-world generator.
            float planeHalf = Fl(Arg("--planehalf"), 150f);
            float cubeHalf = Fl(Arg("--cubehalf"), 0.5f);
            float planeTilt = Fl(Arg("--planetilt"), 0f);
            bool noCube = Flag("--nocube");
            Vector3 spawn = new(0f, cubeHalf, 0f);
            var spawnArg = Arg("--spawn");
            if (spawnArg != null)
            {
                var p = spawnArg.Split(',');
                if (p.Length == 3) spawn = new Vector3(Fl(p[0], 0), Fl(p[1], cubeHalf), Fl(p[2], 0));
            }

            inputFolder = Path.Combine(outDir, "_glb_input");
            if (Directory.Exists(inputFolder)) Directory.Delete(inputFolder, true);
            Directory.CreateDirectory(inputFolder);
            Log($"[flat] plane ±{planeHalf}m @ y=0, cube half={cubeHalf} @ ({spawn.X},{spawn.Y},{spawn.Z})");
            string planeGlb = Path.Combine(inputFolder, "ground.glb");
            GlbGen.WritePlane(planeGlb, planeHalf, cellSize: 10f, tilt: planeTilt);
            glbList = new List<string> { planeGlb };
            if (!noCube)
            {
                // --dmoglb <path>: use an external GLB as the dropper DMO instead of the generated cube.
                string? dmoGlb = Arg("--dmoglb");
                string dmoDst = Path.Combine(inputFolder,
                    dmoGlb != null ? "DMO_" + Path.GetFileNameWithoutExtension(dmoGlb) + ".glb" : "DMO_cube.glb");
                if (dmoGlb != null)
                {
                    File.Copy(Path.GetFullPath(dmoGlb), dmoDst, overwrite: true);
                    Log($"[flat] DMO from external GLB: {dmoGlb} -> {Path.GetFileName(dmoDst)}");
                }
                else GlbGen.WriteCube(dmoDst, spawn, cubeHalf);
                glbList.Add(dmoDst);
            }
            Log($"[flat] wrote {string.Join(" + ", glbList.Select(Path.GetFileName))} (nocube={noCube}, tilt={planeTilt})");
        }

        // ── Tile build ───────────────────────────────────────────────────────────────────────────────
        var targetPlatform = (Arg("--platform")?.ToLowerInvariant()) switch
        {
            "ps3" or "p" => ArenaPlatform.Ps3,
            _ => ArenaPlatform.Xbox360,
        };
        string distRoot = Path.Combine(outDir, "DIST_" + mapName);
        if (Directory.Exists(distRoot)) Directory.Delete(distRoot, true);
        Directory.CreateDirectory(distRoot);

        bool noCensus = Flag("--nocensus");
        // DMO physics: --dmostatic = immovable obstacle; else movable/throwable prop (mass via --dmomass).
        DmoPhysics dmoPhysics = Flag("--dmostatic")
            ? DmoPhysics.StaticObstacle()
            : DmoPhysics.MovableProp(Fl(Arg("--dmomass"), 10f));
        Log($"[world] DMO physics: {(dmoPhysics.Static ? "static obstacle" : $"movable prop, mass={dmoPhysics.Mass}kg")}");
        var options = new TileBuildOptions
        {
            TargetPlatform = targetPlatform,
            EmitNavPower = false,
            EmitDmoCensus = !noCensus,
            DmoBareModel = Flag("--bare"),
            DmoPhysics = dmoPhysics,
            // Default = multibox (shape-hugging box colliders). Pass --dmocolliderres 0 for a single AABB box.
            DmoColliderResolution = (int)Fl(Arg("--dmocolliderres"), 20f),
        };

        Log($"[world] TileBuildPipeline.Build ({targetPlatform})…");
        TileBuildPipeline.Build(inputFolder, distRoot, glbList.ToArray(), options, meshScale: 1f, Log);

        // --injectdmo <rx2>: overwrite the built cube model rx2 in cSim_Global with a prebuilt DMO rx2.
        string? injectDmo = Arg("--injectdmo");
        if (injectDmo != null && File.Exists(injectDmo))
        {
            string csg = Path.Combine(distRoot, "cSim_Global");
            var models = Directory.Exists(csg) ? Directory.GetFiles(csg, "*.rx2") : Array.Empty<string>();
            if (models.Length == 0) Log("[world] --injectdmo: no cSim_Global model to overwrite (run without --nocube).");
            else
            {
                File.Copy(injectDmo, models[0], overwrite: true);
                Log($"[world] injected DMO bytes -> {Path.GetFileName(models[0])} (from {Path.GetFileName(injectDmo)})");
            }
        }

        // ── Pack (unless --nopack) ─────────────────────────────────────────────────────────────────────
        bool noPack = Flag("--nopack");
        string streamTool = "";
        if (noPack)
        {
            Log("[world] --nopack: leaving loose cPres_*/cSim_* folders (no .xsf/.psf).");
        }
        else
        {
            if (!ResolveStreamTool(donotRemove, out streamTool, Log)) return 2;
            Log("[world] DistPackRunner.Run (pack to stream + XML)…");
            DistPackRunner.Run(distRoot, distRoot, donotRemove, streamTool, mapName, options,
                deleteUnpackedAfterPack: true, Log);
        }

        // ── DMO bank: build the worlddmo DMO_<name> bank (dropper delivery) from the built model(s) ──
        if (!noPack)
            DistPackRunner.StageAndPackDmoBank(distRoot, mapName, donotRemove, streamTool, options.TargetPlatform, Log);

        Log("");
        Log($"[world] DIST: {distRoot}");
        foreach (var f in Directory.EnumerateFiles(distRoot).OrderBy(x => x))
            Log($"    {Path.GetFileName(f)}");

        // ── --big: wrap the packed DIST straight into a deployable .big (folds in the old DmoDlcCli) ────
        if (Flag("--big"))
        {
            if (noPack)
            {
                Console.Error.WriteLine("build world --big requires the pack step (remove --nopack).");
                return 2;
            }
            return WrapDistToBig(distRoot, outDir, mapName, args, Arg, Log);
        }

        Log("[world] DONE.");
        return 0;
    }

    /// Wrap a packed world DIST into a deployable Xbox360 <slug>_00000000.big with a freeskate locator
    /// (shared with `build dmo` and the WinForms host via Arena.Scene.DmoDlcExporter).
    private static int WrapDistToBig(string distRoot, string outDir, string name, string[] args,
        Func<string, string?> arg, Action<string> log)
    {
        Vector3 spawn = Vector3.Zero;
        var spawnArg = arg("--spawn");
        if (spawnArg != null)
        {
            var p = spawnArg.Split(',');
            if (p.Length == 3 &&
                float.TryParse(p[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var x) &&
                float.TryParse(p[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var y) &&
                float.TryParse(p[2], NumberStyles.Float, CultureInfo.InvariantCulture, out var z))
                spawn = new Vector3(x, y, z);
        }
        var result = Arena.Scene.DmoDlcExporter.Export(
            distRoot, outDir, name, spawn, arg("--locator"), arg("--category") ?? "Maps", log);
        if (!result.Ok)
        {
            Console.Error.WriteLine("[dlc] FAILED — see errors above.");
            return 1;
        }
        log("[world] DONE.");
        return 0;
    }

    private static bool ResolveStreamTool(string donotRemove, out string streamTool, Action<string> log)
    {
        streamTool = "";
        if (!Directory.Exists(donotRemove))
        {
            Console.Error.WriteLine($"DONOTREMOVE not found: {donotRemove}\n" +
                "Pass --donotremove <path>. It must contain 'Stream File Tool.exe', cpres_xbox/, ctex_xbox/.");
            return false;
        }
        streamTool = Path.Combine(donotRemove, DistPackRunner.StreamToolExeName);
        if (!File.Exists(streamTool))
        {
            Console.Error.WriteLine($"Stream File Tool.exe not found in DONOTREMOVE: {streamTool}");
            return false;
        }
        return true;
    }

    /// Built-in flat test-world geometry (flat plane + unit cube), used only by `--flat`.
    private static class GlbGen
    {
        public static void WritePlane(string path, float half, float cellSize, float tilt = 0f)
        {
            var mat = new MaterialBuilder("ground")
                .WithMetallicRoughnessShader()
                .WithChannelImage(KnownChannel.BaseColor, ImageBuilder.From(new MemoryImage(Checkerboard(64))));

            var mesh = new MeshBuilder<VertexPositionNormal, VertexTexture1>("ground");
            var prim = mesh.UsePrimitive(mat);

            float Y(float x, float z) => tilt <= 0f ? 0f : tilt * ((x + z) / (2f * half) + 1f) * 0.5f;
            Vector3 Nrm() => tilt <= 0f ? new Vector3(0, 1, 0) : Vector3.Normalize(new Vector3(-tilt, 2f * half, -tilt));
            var n = Nrm();

            int cells = Math.Max(1, (int)MathF.Ceiling((half * 2f) / cellSize));
            float step = (half * 2f) / cells;
            for (int ix = 0; ix < cells; ix++)
                for (int iz = 0; iz < cells; iz++)
                {
                    float x0 = -half + ix * step, x1 = x0 + step;
                    float z0 = -half + iz * step, z1 = z0 + step;
                    var a = V(new Vector3(x0, Y(x0, z0), z0), n, new Vector2(0, 0));
                    var b = V(new Vector3(x1, Y(x1, z0), z0), n, new Vector2(1, 0));
                    var c = V(new Vector3(x1, Y(x1, z1), z1), n, new Vector2(1, 1));
                    var d = V(new Vector3(x0, Y(x0, z1), z1), n, new Vector2(0, 1));
                    prim.AddTriangle(a, c, b);
                    prim.AddTriangle(a, d, c);
                }

            Save(mesh, path);
        }

        public static void WriteCube(string path, Vector3 center, float half)
        {
            var mat = new MaterialBuilder("dmo_cube")
                .WithMetallicRoughnessShader()
                .WithChannelImage(KnownChannel.BaseColor, ImageBuilder.From(new MemoryImage(Solid(8, 200, 80, 40))));

            var mesh = new MeshBuilder<VertexPositionNormal, VertexTexture1>("dmo_cube");
            var prim = mesh.UsePrimitive(mat);

            (Vector3 n, Vector3 u, Vector3 v)[] faces =
            {
                (new(1,0,0), new(0,0,1), new(0,1,0)), (new(-1,0,0), new(0,0,-1), new(0,1,0)),
                (new(0,1,0), new(1,0,0), new(0,0,1)), (new(0,-1,0), new(1,0,0), new(0,0,-1)),
                (new(0,0,1), new(-1,0,0), new(0,1,0)), (new(0,0,-1), new(1,0,0), new(0,1,0)),
            };
            foreach (var (nn, u, vv) in faces)
            {
                Vector3 fc = center + nn * half, hu = u * half, hv = vv * half;
                var a = V(fc - hu - hv, nn, new Vector2(0, 0));
                var b = V(fc + hu - hv, nn, new Vector2(1, 0));
                var c = V(fc + hu + hv, nn, new Vector2(1, 1));
                var d = V(fc - hu + hv, nn, new Vector2(0, 1));
                prim.AddTriangle(a, c, b);
                prim.AddTriangle(a, d, c);
            }

            Save(mesh, path);
        }

        private static VertexBuilder<VertexPositionNormal, VertexTexture1, VertexEmpty> V(Vector3 p, Vector3 n, Vector2 uv)
            => new((p, n), uv);

        private static void Save(MeshBuilder<VertexPositionNormal, VertexTexture1> mesh, string path)
        {
            var scene = new SceneBuilder();
            scene.AddRigidMesh(mesh, Matrix4x4.Identity);
            var model = scene.ToGltf2();
            model.SaveGLB(path);
        }

        private static byte[] Checkerboard(int size)
        {
            using var img = new Image<Rgba32>(size, size);
            int c = size / 8;
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                {
                    bool on = ((x / c) + (y / c)) % 2 == 0;
                    img[x, y] = on ? new Rgba32(180, 180, 190) : new Rgba32(90, 90, 100);
                }
            using var ms = new MemoryStream();
            img.SaveAsPng(ms);
            return ms.ToArray();
        }

        private static byte[] Solid(int size, byte r, byte g, byte b)
        {
            using var img = new Image<Rgba32>(size, size, new Rgba32(r, g, b));
            using var ms = new MemoryStream();
            img.SaveAsPng(ms);
            return ms.ToArray();
        }
    }
}
