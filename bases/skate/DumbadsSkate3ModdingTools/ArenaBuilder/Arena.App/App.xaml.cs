using System;
using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Arena.App;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        // This machine's D3D compositing path is broken (same reason the ImGui editor uses Vulkan, per
        // CLAUDE.md) — hardware WPF renders a blank window. Force the CPU rasterizer so the visual tree
        // actually paints. GL viewports (Synth/Physics) render offscreen to bitmaps instead of GLWpfControl.
        System.Windows.Media.RenderOptions.ProcessRenderMode = System.Windows.Interop.RenderMode.SoftwareOnly;

        // Headless render harness: `Arena.App.exe --render <png> [tabIndex]` software-renders the shell
        // to a PNG (WPF RenderTargetBitmap, no visible window needed) and exits. Lets us verify the UI
        // from a background session that can't be screen-captured.
        int renderIdx = Array.IndexOf(e.Args, "--render");
        if (renderIdx >= 0 && renderIdx + 1 < e.Args.Length)
        {
            string outPath = e.Args[renderIdx + 1];
            int tab = renderIdx + 2 < e.Args.Length && int.TryParse(e.Args[renderIdx + 2], out var t) ? t : 0;
            try { RenderShell(outPath, tab); }
            catch (Exception ex) { File.WriteAllText(outPath + ".err.txt", ex.ToString()); }
            Shutdown();
            return;
        }

        // Standalone offscreen-GL smoke test: renders a lit cube via GlOffscreenRenderer to a PNG.
        int glIdx = Array.IndexOf(e.Args, "--gltest");
        if (glIdx >= 0 && glIdx + 1 < e.Args.Length)
        {
            string outPath = e.Args[glIdx + 1];
            try { GlTest(outPath); }
            catch (Exception ex) { File.WriteAllText(outPath + ".err.txt", ex.ToString()); }
            Shutdown();
            return;
        }

        // Full synth->cube pipeline test: generates a checker diffuse, synths its normal map, renders the
        // lit cube (diffuse+normal) via the offscreen renderer to a PNG — exactly what the Synth tab does.
        int synthIdx = Array.IndexOf(e.Args, "--synthtest");
        if (synthIdx >= 0 && synthIdx + 1 < e.Args.Length)
        {
            string outPath = e.Args[synthIdx + 1];
            try { SynthTest(outPath); }
            catch (Exception ex) { File.WriteAllText(outPath + ".err.txt", ex.ToString()); }
            Shutdown();
            return;
        }

        // Headless physics sanity check: drop a box, log its Y trajectory + rest state to a file.
        int phIdx = Array.IndexOf(e.Args, "--physicstest");
        if (phIdx >= 0 && phIdx + 1 < e.Args.Length)
        {
            try { PhysicsTest(e.Args[phIdx + 1]); } catch (Exception ex) { File.WriteAllText(e.Args[phIdx + 1], "ERR: " + ex); }
            Shutdown();
            return;
        }

        // Headless physics-scene render: drop a box, step, render the viewport (ground + box) to a PNG.
        int psIdx = Array.IndexOf(e.Args, "--physscene");
        if (psIdx >= 0 && psIdx + 1 < e.Args.Length)
        {
            string outPath = e.Args[psIdx + 1];
            int frames = psIdx + 2 < e.Args.Length && int.TryParse(e.Args[psIdx + 2], out var fr) ? fr : 40;
            try { PhysSceneTest(outPath, frames); } catch (Exception ex) { File.WriteAllText(outPath + ".err.txt", ex.ToString()); }
            Shutdown();
            return;
        }

        // Headless GLB physics render: load a GLB, drop it, step, render the mesh on the ground.
        int pgIdx = Array.IndexOf(e.Args, "--physglb");
        if (pgIdx >= 0 && pgIdx + 2 < e.Args.Length)
        {
            string glb = e.Args[pgIdx + 1], outPath = e.Args[pgIdx + 2];
            int frames = pgIdx + 3 < e.Args.Length && int.TryParse(e.Args[pgIdx + 3], out var fr) ? fr : 90;
            try { PhysGlbTest(glb, outPath, frames); } catch (Exception ex) { File.WriteAllText(outPath + ".err.txt", ex.ToString()); }
            Shutdown();
            return;
        }

        new MainWindow().Show();
    }

    private static void PhysGlbTest(string glb, string outPath, int frames)
    {
        var parts = Arena.Glb.MeshVertexFlattener.FlattenAllWithOverflowSplits(glb);
        System.Numerics.Vector3 min = new(float.MaxValue), max = new(float.MinValue);
        int totalV = 0, totalI = 0;
        foreach (var r in parts) { min = System.Numerics.Vector3.Min(min, r.Bounds.Min); max = System.Numerics.Vector3.Max(max, r.Bounds.Max); totalV += r.Positions.Count; totalI += r.Indices.Count; }
        System.Numerics.Vector3 c = (min + max) * 0.5f;
        System.Numerics.Vector3 half = System.Numerics.Vector3.Max((max - min) * 0.5f, new System.Numerics.Vector3(0.02f));
        var posNorm = new float[totalV * 6];
        var indices = new uint[totalI];
        var verts = new System.Collections.Generic.List<System.Numerics.Vector3>(totalV);
        var faces = new System.Collections.Generic.List<int>(totalI);
        int vOff = 0, iOff = 0;
        foreach (var r in parts)
        {
            for (int i = 0; i < r.Positions.Count; i++)
            {
                var p = r.Positions[i] - c; var n = i < r.Normals.Count ? r.Normals[i] : System.Numerics.Vector3.UnitY;
                int o = (vOff + i) * 6; posNorm[o] = p.X; posNorm[o + 1] = p.Y; posNorm[o + 2] = p.Z; posNorm[o + 3] = n.X; posNorm[o + 4] = n.Y; posNorm[o + 5] = n.Z;
                verts.Add(p);
            }
            for (int i = 0; i < r.Indices.Count; i++) { indices[iOff + i] = (uint)(vOff + r.Indices[i]); faces.Add(vOff + r.Indices[i]); }
            vOff += r.Positions.Count; iOff += r.Indices.Count;
        }

        var boxes = Arena.Collision.BoxDecomposer.Decompose(verts, faces, 20);
        var contacts = new System.Numerics.Vector3[boxes.Count * 8];
        int kk = 0;
        foreach (var b in boxes)
            for (int s = 0; s < 8; s++)
                contacts[kk++] = b.Center + new System.Numerics.Vector3((s & 1) == 0 ? -b.Half.X : b.Half.X, (s & 2) == 0 ? -b.Half.Y : b.Half.Y, (s & 4) == 0 ? -b.Half.Z : b.Half.Z);

        var sim = new Arena.Physics.RwSimulation(Arena.Pegasus.Collision.DmoPhysics.MovableProp(10f), half, contacts);
        sim.Reset(new System.Numerics.Vector3(0, half.Y + 3f, 0), default, new System.Numerics.Vector3(0.5f, 0.2f, 0.3f));
        for (int f = 0; f < frames; f++) sim.Step();

        using var gl = new Rendering.PhysicsGlRenderer { Target = new System.Numerics.Vector3(0, half.Y, 0), CamDistance = MathF.Max(half.Length() * 3f, 3f), ShowColliders = true };
        gl.SetMesh(posNorm, indices);
        gl.SetCollisionBoxes(boxes);
        SaveFlippedBgra(gl.Render(760, 760, sim.Body.Com, sim.Body.Quat, half), 760, 760, outPath);
    }

    private static void PhysSceneTest(string outPath, int frames)
    {
        var half = new System.Numerics.Vector3(0.5f);
        var sim = new Arena.Physics.RwSimulation(Arena.Pegasus.Collision.DmoPhysics.MovableProp(10f), half);
        sim.Reset(new System.Numerics.Vector3(0, 4f, 0), default, new System.Numerics.Vector3(2.2f, 1.1f, 0.6f));
        for (int f = 0; f < frames; f++) sim.Step();
        using var gl = new Rendering.PhysicsGlRenderer();
        SaveFlippedBgra(gl.Render(720, 720, sim.Body.Com, sim.Body.Quat, half), 720, 720, outPath);
    }

    private static void PhysicsTest(string outPath)
    {
        var sb = new System.Text.StringBuilder();
        var phys = Arena.Pegasus.Collision.DmoPhysics.MovableProp(10f);
        var sim = new Arena.Physics.RwSimulation(phys, new System.Numerics.Vector3(0.5f));
        sim.Reset(new System.Numerics.Vector3(0, 3f, 0), default, new System.Numerics.Vector3(2f, 1f, 0.5f));
        sb.AppendLine($"gravity={sim.Gravity.Y} dt={sim.TimeStep:0.####} invMass={sim.Body.Inertia.InvMass:0.###} invTens={sim.Body.Inertia.InvTens}");
        for (int f = 1; f <= 180; f++)
        {
            sim.Step();
            if (f % 15 == 0 || f <= 6)
                sb.AppendLine($"frame {f,3}: Y={sim.Body.Com.Y,8:0.####}  |v|={sim.Body.Vel.Length(),8:0.##}  |w|={sim.Body.Omega.Length(),6:0.##}  frozen={sim.Body.Frozen}");
        }
        File.WriteAllText(outPath, sb.ToString());
    }

    private static void SynthTest(string outPath)
    {
        // Checker diffuse.
        using var diffuse = new System.Drawing.Bitmap(128, 128);
        for (int y = 0; y < 128; y++)
            for (int x = 0; x < 128; x++)
                diffuse.SetPixel(x, y, ((x / 16 + y / 16) % 2 == 0)
                    ? System.Drawing.Color.FromArgb(210, 180, 140)
                    : System.Drawing.Color.FromArgb(90, 70, 55));
        using var ms = new MemoryStream();
        diffuse.Save(ms, System.Drawing.Imaging.ImageFormat.Png);
        byte[] diffusePng = ms.ToArray();

        byte[] normalPng = Arena.Texture.DerivedTextureGenerator.GenerateNormalMapPngFromImage(
            diffusePng, Arena.Texture.DerivedTextureGenerator.DefaultNormalSettings);

        using var gl = new Rendering.GlOffscreenRenderer();
        using var dBmp = new System.Drawing.Bitmap(new MemoryStream(diffusePng));
        using var nBmp = new System.Drawing.Bitmap(new MemoryStream(normalPng));
        gl.SetTextures(dBmp, nBmp);
        SaveFlippedBgra(gl.Render(480, 480, 0.7f, 0.35f), 480, 480, outPath);
    }

    private static void SaveFlippedBgra(byte[] bgra, int w, int h, string outPath)
    {
        using var bmp = new System.Drawing.Bitmap(w, h, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        var rect = new System.Drawing.Rectangle(0, 0, w, h);
        var data = bmp.LockBits(rect, System.Drawing.Imaging.ImageLockMode.WriteOnly, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        int stride = w * 4;
        for (int y = 0; y < h; y++)
            System.Runtime.InteropServices.Marshal.Copy(bgra, (h - 1 - y) * stride, data.Scan0 + y * stride, stride);
        bmp.UnlockBits(data);
        bmp.Save(outPath, System.Drawing.Imaging.ImageFormat.Png);
    }

    private static void GlTest(string outPath)
    {
        using var gl = new Rendering.GlOffscreenRenderer();
        using var diffuse = new System.Drawing.Bitmap(16, 16);
        using var normal = new System.Drawing.Bitmap(16, 16);
        using (var g = System.Drawing.Graphics.FromImage(diffuse)) g.Clear(System.Drawing.Color.FromArgb(210, 120, 60));
        using (var g = System.Drawing.Graphics.FromImage(normal)) g.Clear(System.Drawing.Color.FromArgb(128, 128, 255));
        gl.SetTextures(diffuse, normal);
        const int w = 480, h = 480;
        byte[] bgra = gl.Render(w, h, 0.7f, 0.4f);

        // BGRA bottom-up -> System.Drawing Bitmap (top-down), flip rows.
        using var bmp = new System.Drawing.Bitmap(w, h, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        var rect = new System.Drawing.Rectangle(0, 0, w, h);
        var data = bmp.LockBits(rect, System.Drawing.Imaging.ImageLockMode.WriteOnly, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        int stride = w * 4;
        for (int y = 0; y < h; y++)
            System.Runtime.InteropServices.Marshal.Copy(bgra, (h - 1 - y) * stride, data.Scan0 + y * stride, stride);
        bmp.UnlockBits(data);
        bmp.Save(outPath, System.Drawing.Imaging.ImageFormat.Png);
    }

    private static void RenderShell(string outPath, int tabIndex)
    {
        const int w = 1300, h = 860;
        var win = new MainWindow();
        win.SelectTab(tabIndex);
        var root = (FrameworkElement)win.Content;
        // Opaque backdrop so the software render isn't transparent (Mica is DWM-only, absent here).
        root.Measure(new Size(w, h));
        root.Arrange(new Rect(0, 0, w, h));
        root.UpdateLayout();

        var rtb = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        // Paint an opaque base first.
        var dv = new DrawingVisual();
        using (var dc = dv.RenderOpen())
            dc.DrawRectangle(new SolidColorBrush(Color.FromRgb(0x1e, 0x1e, 0x1e)), null, new Rect(0, 0, w, h));
        rtb.Render(dv);
        rtb.Render(root);

        var enc = new PngBitmapEncoder();
        enc.Frames.Add(BitmapFrame.Create(rtb));
        using var fs = File.Create(outPath);
        enc.Save(fs);
    }
}
