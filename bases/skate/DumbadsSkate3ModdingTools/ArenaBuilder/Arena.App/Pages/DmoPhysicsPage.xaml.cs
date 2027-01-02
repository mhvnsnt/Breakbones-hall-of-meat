using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Arena.App.Rendering;
using Arena.Pegasus.Collision;
using Arena.Physics;
using Microsoft.Win32;

namespace Arena.App.Pages;

public partial class DmoPhysicsPage : UserControl
{
    private const int ViewSize = 760;

    private readonly PhysicsGlRenderer _gl = new();
    private readonly DispatcherTimer _timer;
    private RwSimulation _sim;
    private WriteableBitmap? _bmp;
    private bool _loading;

    // Collision proxy (default box; a loaded GLB is voxel-decomposed into multiple boxes).
    private Vector3 _half = new(0.5f);
    private Vector3[]? _contacts;
    private System.Collections.Generic.List<Arena.Collision.BoxDecomposer.Box>? _boxes;

    // Mouse: orbit vs pick-drag.
    private bool _orbiting, _picking;
    private System.Windows.Point _lastPos;
    private Vector3 _dragPlanePoint, _dragPlaneNormal;

    public DmoPhysicsPage()
    {
        InitializeComponent();
        ApplyPhysics(DmoPhysics.MovableProp());

        _sim = NewSim();
        DropReset();

        _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(16) };
        _timer.Tick += (_, _) => Tick();
        Loaded += (_, _) => { FrameContainer(); _gl.SetContainer(ContainerMin(), ContainerMax()); RenderScene(); _timer.Start(); };
        Unloaded += (_, _) => { _timer.Stop(); _gl.Dispose(); };
    }

    private RwSimulation NewSim()
    {
        var sim = new RwSimulation(CurrentPhysics(), _half, _contacts);
        sim.UprightEnabled = UprightToggle?.IsChecked == true;
        sim.BoxMin = ContainerMin(); sim.BoxMax = ContainerMax();
        return sim;
    }

    // A large box around the object (room to throw it into the walls); floor at y=0.
    private Vector3 ContainerMin() { float e = MathF.Max(_half.X, _half.Z) * 3f + 3f; return new Vector3(-e, 0f, -e); }
    private Vector3 ContainerMax() { float e = MathF.Max(_half.X, _half.Z) * 3f + 3f; return new Vector3(e, _half.Y * 2f + 6f, e); }

    private void FrameContainer()
    {
        var cmax = ContainerMax();
        _gl.Target = new Vector3(0f, cmax.Y * 0.4f, 0f);
        _gl.CamDistance = MathF.Max(cmax.X * 2.2f, cmax.Y * 1.5f);
    }

    private void DropReset()
    {
        float h = MathF.Max(_half.Y, 0.5f) + 3.5f;
        _sim.Reset(new Vector3(0, h, 0), default, new Vector3(0.6f, 0.3f, 0.4f));
    }

    private void RebuildInertia()
    {
        var fresh = new RwSimulation(CurrentPhysics(), _half, _contacts);
        fresh.Body.Com = _sim.Body.Com;
        fresh.Body.Quat = _sim.Body.Quat;
        fresh.Body.Vel = _sim.Body.Vel;
        fresh.Body.Omega = _sim.Body.Omega;
        fresh.Held = _sim.Held;
        fresh.HandTarget = _sim.HandTarget;
        fresh.UprightEnabled = UprightToggle?.IsChecked == true;
        fresh.BoxMin = ContainerMin(); fresh.BoxMax = ContainerMax();
        _sim = fresh;
    }

    private void Tick()
    {
        float scale = (float)(TimeScaleSlider?.Value ?? 0.25);
        const int sub = 2;
        for (int i = 0; i < sub; i++)
            _sim.Step(_sim.TimeStep * scale / sub);
        RenderScene();
    }

    private void RenderScene()
    {
        byte[] bgra = _gl.Render(ViewSize, ViewSize, _sim.Body.Com, _sim.Body.Quat, _half);
        int stride = ViewSize * 4;
        var flipped = new byte[bgra.Length];
        for (int y = 0; y < ViewSize; y++)
            Array.Copy(bgra, (ViewSize - 1 - y) * stride, flipped, y * stride, stride);
        _bmp ??= new WriteableBitmap(ViewSize, ViewSize, 96, 96, PixelFormats.Bgra32, null);
        _bmp.WritePixels(new Int32Rect(0, 0, ViewSize, ViewSize), flipped, stride, 0);
        CubeImage.Source = _bmp;
    }

    // ── Load GLB ───────────────────────────────────────────────────────
    private void LoadGlb_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog { Filter = "GLB model (*.glb)|*.glb|All files (*.*)|*.*" };
        if (dlg.ShowDialog() != true) return;
        try
        {
            var (posNorm, indices, half, contacts, boxes) = LoadGlbMesh(dlg.FileName);
            _gl.SetMesh(posNorm, indices);
            _gl.SetCollisionBoxes(boxes);
            _half = half;
            // VERIFIED vs na_zd: a dynamic DMO collides as BOX primitives (MappedArray-B), not the mesh. We
            // voxel-decompose the mesh into multiple boxes for an accurate collider; their corners are the
            // contact points. Inertia stays the AABB box (what the DMO builder writes).
            _contacts = contacts;
            _boxes = boxes;
            FrameContainer();
            _gl.SetContainer(ContainerMin(), ContainerMax());
            _sim = NewSim();
            DropReset();
            StatusText.Text = $"Loaded {System.IO.Path.GetFileName(dlg.FileName)} — renders as mesh, collides as {boxes.Count} box collider(s) (as MappedArray-B). Toggle 'Show colliders' to see them.";
        }
        catch (Exception ex) { StatusText.Text = "Load failed: " + ex.Message; }
    }

    private static (float[] posNorm, uint[] indices, Vector3 half, Vector3[] contacts, System.Collections.Generic.List<Arena.Collision.BoxDecomposer.Box> boxes)
        LoadGlbMesh(string path)
        => MergeFlatten(Arena.Glb.MeshVertexFlattener.FlattenAllWithOverflowSplits(path));

    /// Merge every GLB primitive (recentred to the union AABB), voxel-decompose into boxes, and use the boxes'
    /// corners as contact points — the DMO collides as multiple box primitives (MappedArray-B), the render
    /// mesh is only visual. Inertia stays the AABB box (what the DMO builder writes).
    private static (float[] posNorm, uint[] indices, Vector3 half, Vector3[] contacts, System.Collections.Generic.List<Arena.Collision.BoxDecomposer.Box> boxes)
        MergeFlatten(System.Collections.Generic.IReadOnlyList<Arena.Glb.MeshVertexFlattener.Result> parts)
    {
        Vector3 min = new(float.MaxValue), max = new(float.MinValue);
        int totalV = 0, totalI = 0;
        foreach (var r in parts) { min = Vector3.Min(min, r.Bounds.Min); max = Vector3.Max(max, r.Bounds.Max); totalV += r.Positions.Count; totalI += r.Indices.Count; }
        Vector3 c = (min + max) * 0.5f;
        Vector3 half = Vector3.Max((max - min) * 0.5f, new Vector3(0.02f));

        var posNorm = new float[totalV * 6];
        var indices = new uint[totalI];
        var verts = new System.Collections.Generic.List<Vector3>(totalV);   // recentred, for decomposition
        var faces = new System.Collections.Generic.List<int>(totalI);
        int vOff = 0, iOff = 0;
        foreach (var r in parts)
        {
            for (int i = 0; i < r.Positions.Count; i++)
            {
                Vector3 p = r.Positions[i] - c;
                Vector3 nn = i < r.Normals.Count ? r.Normals[i] : Vector3.UnitY;
                int o = (vOff + i) * 6;
                posNorm[o] = p.X; posNorm[o + 1] = p.Y; posNorm[o + 2] = p.Z;
                posNorm[o + 3] = nn.X; posNorm[o + 4] = nn.Y; posNorm[o + 5] = nn.Z;
                verts.Add(p);
            }
            for (int i = 0; i < r.Indices.Count; i++) { indices[iOff + i] = (uint)(vOff + r.Indices[i]); faces.Add(vOff + r.Indices[i]); }
            vOff += r.Positions.Count; iOff += r.Indices.Count;
        }

        var boxes = Arena.Collision.BoxDecomposer.Decompose(verts, faces, resolution: 20);
        var contacts = new Vector3[boxes.Count * 8];
        int k = 0;
        foreach (var b in boxes)
            for (int s = 0; s < 8; s++)
                contacts[k++] = b.Center + new Vector3((s & 1) == 0 ? -b.Half.X : b.Half.X,
                                                       (s & 2) == 0 ? -b.Half.Y : b.Half.Y,
                                                       (s & 4) == 0 ? -b.Half.Z : b.Half.Z);
        return (posNorm, indices, half, contacts, boxes);
    }

    // ── Physics controls ───────────────────────────────────────────────
    public DmoPhysics CurrentPhysics() => new()
    {
        Static = StaticRadio.IsChecked == true,
        Mass = (float)MassSlider.Value,
        StaticFriction = (float)StaticFrictionSlider.Value,
        DynamicFriction = (float)DynamicFrictionSlider.Value,
        Restitution = (float)RestitutionSlider.Value,
        MaxOmega = (float)MaxOmegaSlider.Value,
        AngularDrag = (float)AngularDragSlider.Value,
    };

    private void ApplyPhysics(DmoPhysics p)
    {
        _loading = true;
        StaticRadio.IsChecked = p.Static;
        MovableRadio.IsChecked = !p.Static;
        MassSlider.Value = p.Mass <= 0 ? 10 : p.Mass;
        StaticFrictionSlider.Value = p.StaticFriction;
        DynamicFrictionSlider.Value = p.DynamicFriction;
        RestitutionSlider.Value = p.Restitution;
        MaxOmegaSlider.Value = p.MaxOmega;
        AngularDragSlider.Value = p.AngularDrag;
        _loading = false;
        UpdateLabels();
        UpdateEnabled();
    }

    private void UpdateLabels()
    {
        if (MassValue == null) return;
        MassValue.Text = MassSlider.Value.ToString("0.0");
        StaticFrictionValue.Text = StaticFrictionSlider.Value.ToString("0.00");
        DynamicFrictionValue.Text = DynamicFrictionSlider.Value.ToString("0.00");
        RestitutionValue.Text = RestitutionSlider.Value.ToString("0.00");
        MaxOmegaValue.Text = MaxOmegaSlider.Value.ToString("0.0");
        AngularDragValue.Text = AngularDragSlider.Value.ToString("0.00");
    }

    private void UpdateEnabled()
    {
        if (MassSlider == null) return;
        MassSlider.IsEnabled = StaticRadio.IsChecked != true;
    }

    private void Value_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_loading) return;
        UpdateLabels();
        if (_sim != null) RebuildInertia();
    }

    private void BodyType_Changed(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        UpdateEnabled();
        if (_sim != null) RebuildInertia();
    }

    private void PresetStatic_Click(object sender, RoutedEventArgs e) { ApplyPhysics(DmoPhysics.StaticObstacle()); RebuildInertia(); }
    private void PresetMovable_Click(object sender, RoutedEventArgs e) { ApplyPhysics(DmoPhysics.MovableProp()); RebuildInertia(); }

    // ── Simulation controls ────────────────────────────────────────────
    private void Drop_Click(object sender, RoutedEventArgs e) { DropReset(); StatusText.Text = "Dropped."; }

    private void Grab_Click(object sender, RoutedEventArgs e)
    {
        if (_sim.Held) { _sim.Release(); GrabButton.Content = "Grab"; StatusText.Text = "Released."; }
        else
        {
            // Grab the top-centre in place (no teleport) and lift the hand a little so it dangles from there.
            Vector3 top = _sim.Body.Com + new Vector3(0f, _half.Y, 0f);
            _sim.Grab(top);
            _sim.HandTarget = top + new Vector3(0f, 1.5f, 0f);
            GrabButton.Content = "Release"; StatusText.Text = "Held.";
        }
    }

    private void Throw_Click(object sender, RoutedEventArgs e)
    {
        _sim.Release(new Vector3(6f, 9f, 0f));
        GrabButton.Content = "Grab";
        StatusText.Text = "Thrown (linear velocity, no spin — as the engine does).";
    }

    private void Upright_Changed(object sender, RoutedEventArgs e)
    {
        if (_sim != null) _sim.UprightEnabled = UprightToggle.IsChecked == true;
    }

    private void ShowColliders_Changed(object sender, RoutedEventArgs e)
    {
        _gl.ShowColliders = CollidersToggle.IsChecked == true;
    }

    private void TimeScale_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (TimeScaleValue != null) TimeScaleValue.Text = TimeScaleSlider.Value.ToString("0.00") + "x";
    }

    // ── Mouse: pick-and-drop the object, or orbit the camera ───────────
    private bool ScreenNdc(MouseEventArgs e, out float nx, out float ny)
    {
        var p = e.GetPosition(CubeImage);
        double w = CubeImage.ActualWidth, h = CubeImage.ActualHeight;
        double side = Math.Min(w, h);              // the square render is Uniform-fit + letterboxed
        double ox = (w - side) / 2, oy = (h - side) / 2;
        double cx = (p.X - ox) / side, cy = (p.Y - oy) / side;
        nx = (float)(cx * 2 - 1); ny = (float)(1 - cy * 2);
        return cx >= 0 && cx <= 1 && cy >= 0 && cy <= 1;
    }

    private void Cube_MouseDown(object sender, MouseButtonEventArgs e)
    {
        CubeImage.CaptureMouse();
        _lastPos = e.GetPosition(CubeImage);
        if (ScreenNdc(e, out float nx, out float ny))
        {
            _gl.ScreenToRay(nx, ny, out Vector3 o, out Vector3 d);
            float radius = MathF.Max(_half.Length(), 0.3f);
            // ray-sphere: closest distance from Com to the ray.
            Vector3 oc = _sim.Body.Com - o;
            float tca = Vector3.Dot(oc, d);
            float d2 = oc.LengthSquared() - tca * tca;
            if (tca > 0 && d2 <= radius * radius)
            {
                float thc = MathF.Sqrt(MathF.Max(radius * radius - d2, 0f));
                Vector3 grabPoint = o + d * (tca - thc);   // where the ray enters the object — the pivot
                _picking = true;
                _sim.Grab(grabPoint);
                _dragPlanePoint = grabPoint;
                _dragPlaneNormal = -d;              // camera-facing plane through the grab point
                return;
            }
        }
        _orbiting = true;
    }

    private void Cube_MouseMove(object sender, MouseEventArgs e)
    {
        if (_picking)
        {
            if (ScreenNdc(e, out float nx, out float ny))
            {
                _gl.ScreenToRay(nx, ny, out Vector3 o, out Vector3 d);
                float denom = Vector3.Dot(d, _dragPlaneNormal);
                if (MathF.Abs(denom) > 1e-5f)
                {
                    float t = Vector3.Dot(_dragPlanePoint - o, _dragPlaneNormal) / denom;
                    Vector3 hit = o + d * t;
                    hit.Y = MathF.Max(hit.Y, GroundClearance); // keep the hand above the floor (body hangs below)
                    _sim.HandTarget = hit;
                }
            }
        }
        else if (_orbiting)
        {
            var p = e.GetPosition(CubeImage);
            _gl.Orbit((float)(p.X - _lastPos.X) * 0.008f, (float)(p.Y - _lastPos.Y) * 0.008f);
            _lastPos = p;
        }
    }

    private const float GroundClearance = 0.02f;

    private void Cube_MouseUp(object sender, MouseButtonEventArgs e)
    {
        CubeImage.ReleaseMouseCapture();
        if (_picking)
        {
            _picking = false;
            // Keep the linear + angular momentum the grab built up (a flick throws it with spin). Clamp a
            // very fast flick so it isn't an absurd launch.
            Vector3 v = _sim.Body.Vel;
            float sp = v.Length();
            if (sp > 18f) _sim.Body.Vel = v * (18f / sp);
            _sim.Release();
            StatusText.Text = "Released.";
        }
        _orbiting = false;
    }

    private void Cube_MouseWheel(object sender, MouseWheelEventArgs e) => _gl.Zoom(-0.6f * (e.Delta / 120f));
}
