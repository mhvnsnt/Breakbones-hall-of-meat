using OpenTK.Graphics.OpenGL4;
using OpenTK.Mathematics;
using OpenTK.Windowing.Desktop;
using NVec3 = System.Numerics.Vector3;
using NQuat = System.Numerics.Quaternion;

namespace Arena.App.Rendering;

/// <summary>
/// Offscreen scene renderer for the DMO physics preview: a checkered ground plane + a lit box drawn at the
/// simulation's world transform, viewed from an orbit camera. Hidden GLFW context + FBO + pixel readback
/// (this machine's WPF is software-only, so no GLWpfControl).
/// </summary>
public sealed class PhysicsGlRenderer : IDisposable
{
    private NativeWindow? _win;
    private int _fbo, _colorTex, _depthRbo, _w, _h;
    private int _program, _cubeVao, _cubeVbo, _cubeEbo, _groundVao, _groundVbo;
    private int _meshVao, _meshVbo, _meshEbo, _meshCount;
    private int _boxVao, _boxVbo, _boxLineVerts;
    private int _containerVao, _containerVbo, _containerLineVerts;
    private int _uModel, _uView, _uProj, _uColor, _uLight, _uIsGround;

    public float CamYaw = 0.7f, CamPitch = 0.5f, CamDistance = 6f;
    public NVec3 Target = new(0f, 0.6f, 0f);
    public bool ShowColliders;

    private void Ensure(int w, int h)
    {
        w = Math.Max(1, w); h = Math.Max(1, h);
        if (_win == null)
        {
            _win = new NativeWindow(new NativeWindowSettings
            {
                StartVisible = false,
                StartFocused = false,
                APIVersion = new Version(3, 3),
                Profile = OpenTK.Windowing.Common.ContextProfile.Core,
                ClientSize = new Vector2i(w, h),
                Title = "arena-physics",
            });
            _win.Context.MakeCurrent();
            GL.Enable(EnableCap.DepthTest);
            GL.Enable(EnableCap.CullFace);
            GL.CullFace(CullFaceMode.Back);
            BuildProgram();
            BuildGeometry();
            _w = 0; _h = 0;
        }
        _win.Context.MakeCurrent();
        if (w != _w || h != _h) { _w = w; _h = h; BuildFbo(); }
    }

    private void BuildFbo()
    {
        if (_fbo == 0) _fbo = GL.GenFramebuffer();
        if (_colorTex == 0) _colorTex = GL.GenTexture();
        if (_depthRbo == 0) _depthRbo = GL.GenRenderbuffer();
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        GL.BindTexture(TextureTarget.Texture2D, _colorTex);
        GL.TexImage2D(TextureTarget.Texture2D, 0, PixelInternalFormat.Rgba8, _w, _h, 0, PixelFormat.Rgba, PixelType.UnsignedByte, IntPtr.Zero);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)TextureMinFilter.Linear);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)TextureMagFilter.Linear);
        GL.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0, TextureTarget.Texture2D, _colorTex, 0);
        GL.BindRenderbuffer(RenderbufferTarget.Renderbuffer, _depthRbo);
        GL.RenderbufferStorage(RenderbufferTarget.Renderbuffer, RenderbufferStorage.DepthComponent24, _w, _h);
        GL.FramebufferRenderbuffer(FramebufferTarget.Framebuffer, FramebufferAttachment.DepthAttachment, RenderbufferTarget.Renderbuffer, _depthRbo);
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    /// <summary>Renders the ground + a box at (com, quat) scaled by halfExtents; returns BGRA (bottom-up).</summary>
    public byte[] Render(int w, int h, NVec3 com, NQuat quat, NVec3 halfExtents)
    {
        Ensure(w, h);
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        GL.Viewport(0, 0, _w, _h);
        GL.ClearColor(0.055f, 0.055f, 0.06f, 1f);
        GL.Clear(ClearBufferMask.ColorBufferBit | ClearBufferMask.DepthBufferBit);
        GL.UseProgram(_program);

        var target = new Vector3(Target.X, Target.Y, Target.Z);
        var eye = target + CamDistance * new Vector3(
            MathF.Cos(CamPitch) * MathF.Sin(CamYaw),
            MathF.Sin(CamPitch),
            MathF.Cos(CamPitch) * MathF.Cos(CamYaw));
        Matrix4 view = Matrix4.LookAt(eye, target, Vector3.UnitY);
        Matrix4 proj = Matrix4.CreatePerspectiveFieldOfView(MathHelper.DegreesToRadians(42f), _w / (float)_h, 0.05f, 400f);
        GL.UniformMatrix4(_uView, false, ref view);
        GL.UniformMatrix4(_uProj, false, ref proj);
        GL.Uniform3(_uLight, Vector3.Normalize(new Vector3(0.4f, 0.8f, 0.5f)));

        // Ground (double-sided so it shows regardless of the orbit angle).
        GL.Disable(EnableCap.CullFace);
        Matrix4 groundModel = Matrix4.Identity;
        GL.UniformMatrix4(_uModel, false, ref groundModel);
        GL.Uniform3(_uColor, new Vector3(0.14f, 0.14f, 0.16f));
        GL.Uniform1(_uIsGround, 1);
        GL.BindVertexArray(_groundVao);
        GL.DrawArrays(OpenTK.Graphics.OpenGL4.PrimitiveType.Triangles, 0, 6);
        GL.Enable(EnableCap.CullFace);

        Matrix4 rotTrans =
            Matrix4.CreateFromQuaternion(new Quaternion(quat.X, quat.Y, quat.Z, quat.W)) *
            Matrix4.CreateTranslation(com.X, com.Y, com.Z);
        GL.Uniform3(_uColor, new Vector3(0.82f, 0.42f, 0.20f));
        GL.Uniform1(_uIsGround, 0);
        if (_meshCount > 0)
        {
            // Loaded mesh vertices are already real-size (recentred) — rotate/translate only, NO scale.
            GL.UniformMatrix4(_uModel, false, ref rotTrans);
            GL.BindVertexArray(_meshVao);
            GL.DrawElements(OpenTK.Graphics.OpenGL4.PrimitiveType.Triangles, _meshCount, DrawElementsType.UnsignedInt, 0);
        }
        else
        {
            // Built-in unit cube (±1) — scale by half-extents.
            Matrix4 boxModel = Matrix4.CreateScale(halfExtents.X, halfExtents.Y, halfExtents.Z) * rotTrans;
            GL.UniformMatrix4(_uModel, false, ref boxModel);
            GL.BindVertexArray(_cubeVao);
            GL.DrawElements(OpenTK.Graphics.OpenGL4.PrimitiveType.Triangles, 36, DrawElementsType.UnsignedInt, 0);
        }

        // Container box (the walls/ceiling the object bounces inside) — wireframe cage in world space.
        if (_containerLineVerts > 0)
        {
            Matrix4 id = Matrix4.Identity;
            GL.UniformMatrix4(_uModel, false, ref id);
            GL.Uniform3(_uColor, new Vector3(0.42f, 0.47f, 0.60f));
            GL.Uniform1(_uIsGround, 2); // flat, unlit
            GL.BindVertexArray(_containerVao);
            GL.DrawArrays(OpenTK.Graphics.OpenGL4.PrimitiveType.Lines, 0, _containerLineVerts);
        }

        // Collision-box wireframe overlay (same body transform).
        if (ShowColliders && _boxLineVerts > 0)
        {
            GL.UniformMatrix4(_uModel, false, ref rotTrans);
            GL.Uniform3(_uColor, new Vector3(0.25f, 1f, 0.4f));
            GL.Uniform1(_uIsGround, 2); // flat, unlit
            GL.Disable(EnableCap.DepthTest);
            GL.BindVertexArray(_boxVao);
            GL.DrawArrays(OpenTK.Graphics.OpenGL4.PrimitiveType.Lines, 0, _boxLineVerts);
            GL.Enable(EnableCap.DepthTest);
        }

        var px = new byte[_w * _h * 4];
        GL.ReadPixels(0, 0, _w, _h, PixelFormat.Bgra, PixelType.UnsignedByte, px);
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        return px;
    }

    public void Orbit(float dYaw, float dPitch)
    {
        CamYaw += dYaw;
        CamPitch = Math.Clamp(CamPitch + dPitch, -1.4f, 1.4f);
    }

    public void Zoom(float delta) => CamDistance = Math.Clamp(CamDistance + delta, 2f, 60f);

    /// Upload a custom mesh (interleaved pos+normal, 6 floats/vertex) to draw instead of the built-in cube.
    public void SetMesh(float[] posNorm, uint[] indices)
    {
        Ensure(_w < 1 ? 720 : _w, _h < 1 ? 720 : _h);
        _win!.Context.MakeCurrent();
        if (_meshVao == 0) { _meshVao = GL.GenVertexArray(); _meshVbo = GL.GenBuffer(); _meshEbo = GL.GenBuffer(); }
        GL.BindVertexArray(_meshVao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _meshVbo);
        GL.BufferData(BufferTarget.ArrayBuffer, posNorm.Length * sizeof(float), posNorm, BufferUsageHint.StaticDraw);
        GL.BindBuffer(BufferTarget.ElementArrayBuffer, _meshEbo);
        GL.BufferData(BufferTarget.ElementArrayBuffer, indices.Length * sizeof(uint), indices, BufferUsageHint.StaticDraw);
        SetPosNorm();
        _meshCount = indices.Length;
    }

    public void ClearMesh() => _meshCount = 0;

    /// Upload the container box (world-space min/max) as a wireframe cage the object bounces inside.
    public void SetContainer(NVec3 min, NVec3 max)
    {
        Ensure(_w < 1 ? 720 : _w, _h < 1 ? 720 : _h);
        _win!.Context.MakeCurrent();
        var cpt = new NVec3[8];
        for (int s = 0; s < 8; s++)
            cpt[s] = new NVec3((s & 1) == 0 ? min.X : max.X,
                               (s & 2) == 0 ? min.Y : max.Y,
                               (s & 4) == 0 ? min.Z : max.Z);
        int[,] edges = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
        var lines = new System.Collections.Generic.List<float>(12 * 2 * 6);
        for (int e = 0; e < 12; e++)
            for (int j = 0; j < 2; j++)
            {
                var p = cpt[edges[e, j]];
                lines.Add(p.X); lines.Add(p.Y); lines.Add(p.Z); lines.Add(0); lines.Add(1); lines.Add(0);
            }
        if (_containerVao == 0) { _containerVao = GL.GenVertexArray(); _containerVbo = GL.GenBuffer(); }
        GL.BindVertexArray(_containerVao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _containerVbo);
        var arr = lines.ToArray();
        GL.BufferData(BufferTarget.ArrayBuffer, arr.Length * sizeof(float), arr, BufferUsageHint.StaticDraw);
        SetPosNorm();
        _containerLineVerts = 24;
    }

    /// Upload the collision boxes as a wireframe (12 edges each) to overlay on the mesh.
    public void SetCollisionBoxes(System.Collections.Generic.List<Arena.Collision.BoxDecomposer.Box> boxes)
    {
        Ensure(_w < 1 ? 720 : _w, _h < 1 ? 720 : _h);
        _win!.Context.MakeCurrent();
        // 12 edges * 2 verts * 6 floats (pos+dummy-normal).
        var lines = new System.Collections.Generic.List<float>(boxes.Count * 12 * 2 * 6);
        int[,] edges = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
        foreach (var b in boxes)
        {
            var cpt = new NVec3[8];
            for (int s = 0; s < 8; s++)
                cpt[s] = b.Center + new NVec3((s & 1) == 0 ? -b.Half.X : b.Half.X,
                                              (s & 2) == 0 ? -b.Half.Y : b.Half.Y,
                                              (s & 4) == 0 ? -b.Half.Z : b.Half.Z);
            for (int e = 0; e < 12; e++)
                for (int j = 0; j < 2; j++)
                {
                    var p = cpt[edges[e, j]];
                    lines.Add(p.X); lines.Add(p.Y); lines.Add(p.Z); lines.Add(0); lines.Add(1); lines.Add(0);
                }
        }
        if (_boxVao == 0) { _boxVao = GL.GenVertexArray(); _boxVbo = GL.GenBuffer(); }
        GL.BindVertexArray(_boxVao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _boxVbo);
        var arr = lines.ToArray();
        GL.BufferData(BufferTarget.ArrayBuffer, arr.Length * sizeof(float), arr, BufferUsageHint.StaticDraw);
        SetPosNorm();
        _boxLineVerts = boxes.Count * 12 * 2;
    }

    /// World-space pick ray for a normalized-device coord (nx,ny in [-1,1], y up).
    public void ScreenToRay(float nx, float ny, out NVec3 origin, out NVec3 dir)
    {
        var target = new Vector3(Target.X, Target.Y, Target.Z);
        var eye = target + CamDistance * new Vector3(
            MathF.Cos(CamPitch) * MathF.Sin(CamYaw), MathF.Sin(CamPitch), MathF.Cos(CamPitch) * MathF.Cos(CamYaw));
        Matrix4 view = Matrix4.LookAt(eye, target, Vector3.UnitY);
        float aspect = _w > 0 && _h > 0 ? _w / (float)_h : 1f;
        Matrix4 proj = Matrix4.CreatePerspectiveFieldOfView(MathHelper.DegreesToRadians(42f), aspect, 0.05f, 400f);
        Matrix4 inv = Matrix4.Invert(view * proj);
        Vector4 pNear = new Vector4(nx, ny, -1f, 1f) * inv;
        Vector4 pFar = new Vector4(nx, ny, 1f, 1f) * inv;
        pNear /= pNear.W; pFar /= pFar.W;
        origin = new NVec3(eye.X, eye.Y, eye.Z);
        Vector3 d = Vector3.Normalize(pFar.Xyz - pNear.Xyz);
        dir = new NVec3(d.X, d.Y, d.Z);
    }

    private void BuildGeometry()
    {
        // Unit cube (pos + normal), 24 verts / 36 indices.
        float[] cube =
        {
            -1,-1, 1, 0,0,1,   1,-1, 1, 0,0,1,   1,1, 1, 0,0,1,  -1,1, 1, 0,0,1,
             1,-1,-1, 0,0,-1, -1,-1,-1, 0,0,-1, -1,1,-1, 0,0,-1,  1,1,-1, 0,0,-1,
             1,-1, 1, 1,0,0,   1,-1,-1, 1,0,0,   1,1,-1, 1,0,0,   1,1, 1, 1,0,0,
            -1,-1,-1,-1,0,0,  -1,-1, 1,-1,0,0,  -1,1, 1,-1,0,0,  -1,1,-1,-1,0,0,
            -1,1, 1, 0,1,0,    1,1, 1, 0,1,0,    1,1,-1, 0,1,0,  -1,1,-1, 0,1,0,
            -1,-1,-1, 0,-1,0,  1,-1,-1, 0,-1,0,  1,-1, 1, 0,-1,0,-1,-1, 1, 0,-1,0,
        };
        uint[] idx =
        {
            0,1,2, 0,2,3,  4,5,6, 4,6,7,  8,9,10, 8,10,11,
            12,13,14, 12,14,15,  16,17,18, 16,18,19,  20,21,22, 20,22,23,
        };
        _cubeVao = GL.GenVertexArray();
        _cubeVbo = GL.GenBuffer();
        _cubeEbo = GL.GenBuffer();
        GL.BindVertexArray(_cubeVao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _cubeVbo);
        GL.BufferData(BufferTarget.ArrayBuffer, cube.Length * sizeof(float), cube, BufferUsageHint.StaticDraw);
        GL.BindBuffer(BufferTarget.ElementArrayBuffer, _cubeEbo);
        GL.BufferData(BufferTarget.ElementArrayBuffer, idx.Length * sizeof(uint), idx, BufferUsageHint.StaticDraw);
        SetPosNorm();

        // Ground quad (2 tris) at y=0, ±40, normal up.
        const float g = 40f;
        float[] ground =
        {
            -g,0,-g, 0,1,0,   g,0,-g, 0,1,0,   g,0, g, 0,1,0,
            -g,0,-g, 0,1,0,   g,0, g, 0,1,0,  -g,0, g, 0,1,0,
        };
        _groundVao = GL.GenVertexArray();
        _groundVbo = GL.GenBuffer();
        GL.BindVertexArray(_groundVao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _groundVbo);
        GL.BufferData(BufferTarget.ArrayBuffer, ground.Length * sizeof(float), ground, BufferUsageHint.StaticDraw);
        SetPosNorm();
    }

    private static void SetPosNorm()
    {
        const int stride = 6 * sizeof(float);
        GL.EnableVertexAttribArray(0);
        GL.VertexAttribPointer(0, 3, VertexAttribPointerType.Float, false, stride, 0);
        GL.EnableVertexAttribArray(1);
        GL.VertexAttribPointer(1, 3, VertexAttribPointerType.Float, false, stride, 3 * sizeof(float));
    }

    private void BuildProgram()
    {
        _program = Compile(Vs, Fs);
        _uModel = GL.GetUniformLocation(_program, "uModel");
        _uView = GL.GetUniformLocation(_program, "uView");
        _uProj = GL.GetUniformLocation(_program, "uProj");
        _uColor = GL.GetUniformLocation(_program, "uColor");
        _uLight = GL.GetUniformLocation(_program, "uLightDir");
        _uIsGround = GL.GetUniformLocation(_program, "uIsGround");
    }

    private static int Compile(string vs, string fs)
    {
        int v = GL.CreateShader(ShaderType.VertexShader); GL.ShaderSource(v, vs); GL.CompileShader(v);
        GL.GetShader(v, ShaderParameter.CompileStatus, out int okv);
        if (okv == 0) throw new InvalidOperationException("VS: " + GL.GetShaderInfoLog(v));
        int f = GL.CreateShader(ShaderType.FragmentShader); GL.ShaderSource(f, fs); GL.CompileShader(f);
        GL.GetShader(f, ShaderParameter.CompileStatus, out int okf);
        if (okf == 0) throw new InvalidOperationException("FS: " + GL.GetShaderInfoLog(f));
        int p = GL.CreateProgram(); GL.AttachShader(p, v); GL.AttachShader(p, f); GL.LinkProgram(p);
        GL.DeleteShader(v); GL.DeleteShader(f);
        return p;
    }

    public void Dispose()
    {
        if (_win == null) return;
        _win.Context.MakeCurrent();
        if (_program != 0) GL.DeleteProgram(_program);
        if (_cubeVbo != 0) GL.DeleteBuffer(_cubeVbo);
        if (_cubeEbo != 0) GL.DeleteBuffer(_cubeEbo);
        if (_cubeVao != 0) GL.DeleteVertexArray(_cubeVao);
        if (_groundVbo != 0) GL.DeleteBuffer(_groundVbo);
        if (_groundVao != 0) GL.DeleteVertexArray(_groundVao);
        if (_fbo != 0) GL.DeleteFramebuffer(_fbo);
        if (_colorTex != 0) GL.DeleteTexture(_colorTex);
        if (_depthRbo != 0) GL.DeleteRenderbuffer(_depthRbo);
        _win.Dispose();
        _win = null;
    }

    private const string Vs = """
        #version 330 core
        layout(location=0) in vec3 aPos;
        layout(location=1) in vec3 aNormal;
        uniform mat4 uModel; uniform mat4 uView; uniform mat4 uProj;
        out vec3 vN; out vec3 vWorld;
        void main(){ vec4 wp = uModel*vec4(aPos,1.0); vWorld = wp.xyz; vN = mat3(uModel)*aNormal; gl_Position = uProj*uView*wp; }
        """;

    private const string Fs = """
        #version 330 core
        in vec3 vN; in vec3 vWorld; out vec4 FragColor;
        uniform vec3 uColor; uniform vec3 uLightDir; uniform int uIsGround;
        void main(){
            if (uIsGround == 2){ FragColor = vec4(uColor, 1.0); return; } // flat/unlit (wireframe)
            vec3 n = normalize(vN);
            float ndl = max(dot(n, normalize(uLightDir)), 0.0);
            float sh = 0.4 + 0.6*ndl;
            vec3 c = uColor;
            if (uIsGround == 1){
                float ch = mod(floor(vWorld.x) + floor(vWorld.z), 2.0);
                c = mix(vec3(0.22,0.23,0.27), vec3(0.31,0.33,0.38), ch);
                float d = clamp(length(vWorld.xz)/34.0, 0.0, 1.0);
                c = mix(c, vec3(0.07,0.07,0.08), d);
            }
            FragColor = vec4(c*sh, 1.0);
        }
        """;
}
