using System.Drawing;
using System.Drawing.Imaging;
using OpenTK.Graphics.OpenGL4;
using OpenTK.Mathematics;

namespace Arena.App.Rendering;

/// <summary>
/// Renders a lit, normal-mapped cube for the Synth Normal Map preview. Pure OpenTK GL — drives any GL
/// context (WinForms GLControl or WPF GLWpfControl). Extracted from the old TextureSynthPreviewForm.
/// </summary>
public sealed class CubeGlRenderer : IDisposable
{
    private const float MinCameraDistance = 2.0f;
    private const float MaxCameraDistance = 12.0f;
    private bool _initialized;
    private int _program;
    private int _vao;
    private int _vbo;
    private int _ebo;
    private int _diffuseTex;
    private int _normalTex;
    private int _width = 1;
    private int _height = 1;
    private int _uModel;
    private int _uView;
    private int _uProj;
    private int _uLightDir;
    private float _cameraDistance = 5.2f;
    private float _bgGray = 0.094f;

    public bool HasTextures => _diffuseTex != 0 && _normalTex != 0;

    public void Initialize()
    {
        if (_initialized) return;

        GL.Enable(EnableCap.DepthTest);
        GL.Enable(EnableCap.CullFace);
        GL.CullFace(CullFaceMode.Back);
        GL.ClearColor(_bgGray, _bgGray, _bgGray, 1f);

        _program = CreateProgram(VertexShaderSource, FragmentShaderSource);
        _uModel = GL.GetUniformLocation(_program, "uModel");
        _uView = GL.GetUniformLocation(_program, "uView");
        _uProj = GL.GetUniformLocation(_program, "uProj");
        _uLightDir = GL.GetUniformLocation(_program, "uLightDir");

        BuildCubeBuffers();
        _initialized = true;
    }

    public void Resize(int width, int height)
    {
        _width = Math.Max(1, width);
        _height = Math.Max(1, height);
        GL.Viewport(0, 0, _width, _height);
    }

    public void SetTextures(Bitmap diffuse, Bitmap normal)
    {
        if (!_initialized) return;
        _diffuseTex = UploadTexture(_diffuseTex, diffuse);
        _normalTex = UploadTexture(_normalTex, normal);
    }

    public void AdjustZoom(float deltaDistance)
    {
        _cameraDistance = Math.Clamp(_cameraDistance + deltaDistance, MinCameraDistance, MaxCameraDistance);
    }

    public void SetBackgroundGray(float gray)
    {
        _bgGray = Math.Clamp(gray, 0f, 1f);
        if (_initialized)
            GL.ClearColor(_bgGray, _bgGray, _bgGray, 1f);
    }

    public void Render(float yaw, float pitch)
    {
        if (!_initialized) return;
        GL.Clear(ClearBufferMask.ColorBufferBit | ClearBufferMask.DepthBufferBit);
        if (_diffuseTex == 0 || _normalTex == 0) return;

        GL.UseProgram(_program);
        GL.BindVertexArray(_vao);

        Matrix4 model = Matrix4.CreateRotationX(pitch) * Matrix4.CreateRotationY(yaw);
        Matrix4 view = Matrix4.LookAt(new Vector3(0, 0, _cameraDistance), Vector3.Zero, Vector3.UnitY);
        Matrix4 proj = Matrix4.CreatePerspectiveFieldOfView(MathHelper.DegreesToRadians(45f), _width / (float)_height, 0.1f, 100f);
        GL.UniformMatrix4(_uModel, false, ref model);
        GL.UniformMatrix4(_uView, false, ref view);
        GL.UniformMatrix4(_uProj, false, ref proj);
        GL.Uniform3(_uLightDir, Vector3.Normalize(new Vector3(0.45f, 0.55f, 1f)));

        GL.ActiveTexture(TextureUnit.Texture0);
        GL.BindTexture(TextureTarget.Texture2D, _diffuseTex);
        GL.ActiveTexture(TextureUnit.Texture1);
        GL.BindTexture(TextureTarget.Texture2D, _normalTex);
        GL.Uniform1(GL.GetUniformLocation(_program, "uDiffuseTex"), 0);
        GL.Uniform1(GL.GetUniformLocation(_program, "uNormalTex"), 1);

        GL.DrawElements(OpenTK.Graphics.OpenGL4.PrimitiveType.Triangles, 36, DrawElementsType.UnsignedInt, 0);
    }

    private void BuildCubeBuffers()
    {
        float[] verts =
        [
            // pos                normal          tangent         uv
            -1,-1, 1,  0,0,1,    1,0,0,         0,1,
             1,-1, 1,  0,0,1,    1,0,0,         1,1,
             1, 1, 1,  0,0,1,    1,0,0,         1,0,
            -1, 1, 1,  0,0,1,    1,0,0,         0,0,
             1,-1, 1,  1,0,0,    0,0,-1,        0,1,
             1,-1,-1,  1,0,0,    0,0,-1,        1,1,
             1, 1,-1,  1,0,0,    0,0,-1,        1,0,
             1, 1, 1,  1,0,0,    0,0,-1,        0,0,
             1,-1,-1,  0,0,-1,   -1,0,0,        0,1,
            -1,-1,-1,  0,0,-1,   -1,0,0,        1,1,
            -1, 1,-1,  0,0,-1,   -1,0,0,        1,0,
             1, 1,-1,  0,0,-1,   -1,0,0,        0,0,
            -1,-1,-1, -1,0,0,    0,0,1,         0,1,
            -1,-1, 1, -1,0,0,    0,0,1,         1,1,
            -1, 1, 1, -1,0,0,    0,0,1,         1,0,
            -1, 1,-1, -1,0,0,    0,0,1,         0,0,
            -1, 1, 1,  0,1,0,    1,0,0,         0,1,
             1, 1, 1,  0,1,0,    1,0,0,         1,1,
             1, 1,-1,  0,1,0,    1,0,0,         1,0,
            -1, 1,-1,  0,1,0,    1,0,0,         0,0,
            -1,-1,-1,  0,-1,0,   1,0,0,         0,1,
             1,-1,-1,  0,-1,0,   1,0,0,         1,1,
             1,-1, 1,  0,-1,0,   1,0,0,         1,0,
            -1,-1, 1,  0,-1,0,   1,0,0,         0,0,
        ];

        uint[] indices =
        [
            0,1,2, 0,2,3,
            4,5,6, 4,6,7,
            8,9,10, 8,10,11,
            12,13,14, 12,14,15,
            16,17,18, 16,18,19,
            20,21,22, 20,22,23
        ];

        _vao = GL.GenVertexArray();
        _vbo = GL.GenBuffer();
        _ebo = GL.GenBuffer();
        GL.BindVertexArray(_vao);
        GL.BindBuffer(BufferTarget.ArrayBuffer, _vbo);
        GL.BufferData(BufferTarget.ArrayBuffer, verts.Length * sizeof(float), verts, BufferUsageHint.StaticDraw);
        GL.BindBuffer(BufferTarget.ElementArrayBuffer, _ebo);
        GL.BufferData(BufferTarget.ElementArrayBuffer, indices.Length * sizeof(uint), indices, BufferUsageHint.StaticDraw);

        const int stride = 11 * sizeof(float);
        GL.EnableVertexAttribArray(0);
        GL.VertexAttribPointer(0, 3, VertexAttribPointerType.Float, false, stride, 0);
        GL.EnableVertexAttribArray(1);
        GL.VertexAttribPointer(1, 3, VertexAttribPointerType.Float, false, stride, 3 * sizeof(float));
        GL.EnableVertexAttribArray(2);
        GL.VertexAttribPointer(2, 3, VertexAttribPointerType.Float, false, stride, 6 * sizeof(float));
        GL.EnableVertexAttribArray(3);
        GL.VertexAttribPointer(3, 2, VertexAttribPointerType.Float, false, stride, 9 * sizeof(float));
    }

    private static int UploadTexture(int existingTex, Bitmap bitmap)
    {
        if (existingTex == 0)
            existingTex = GL.GenTexture();
        GL.BindTexture(TextureTarget.Texture2D, existingTex);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)TextureMinFilter.LinearMipmapLinear);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)TextureMagFilter.Linear);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)OpenTK.Graphics.OpenGL4.TextureWrapMode.Repeat);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)OpenTK.Graphics.OpenGL4.TextureWrapMode.Repeat);

        var rect = new Rectangle(0, 0, bitmap.Width, bitmap.Height);
        var data = bitmap.LockBits(rect, ImageLockMode.ReadOnly, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        try
        {
            GL.TexImage2D(TextureTarget.Texture2D, 0, PixelInternalFormat.Rgba8, bitmap.Width, bitmap.Height, 0, OpenTK.Graphics.OpenGL4.PixelFormat.Bgra, PixelType.UnsignedByte, data.Scan0);
            GL.GenerateMipmap(GenerateMipmapTarget.Texture2D);
        }
        finally
        {
            bitmap.UnlockBits(data);
        }
        return existingTex;
    }

    private static int CreateProgram(string vs, string fs)
    {
        int v = GL.CreateShader(ShaderType.VertexShader);
        GL.ShaderSource(v, vs);
        GL.CompileShader(v);
        GL.GetShader(v, ShaderParameter.CompileStatus, out int okV);
        if (okV == 0) throw new InvalidOperationException("Vertex shader compile failed: " + GL.GetShaderInfoLog(v));

        int f = GL.CreateShader(ShaderType.FragmentShader);
        GL.ShaderSource(f, fs);
        GL.CompileShader(f);
        GL.GetShader(f, ShaderParameter.CompileStatus, out int okF);
        if (okF == 0) throw new InvalidOperationException("Fragment shader compile failed: " + GL.GetShaderInfoLog(f));

        int p = GL.CreateProgram();
        GL.AttachShader(p, v);
        GL.AttachShader(p, f);
        GL.LinkProgram(p);
        GL.GetProgram(p, GetProgramParameterName.LinkStatus, out int okP);
        if (okP == 0) throw new InvalidOperationException("Program link failed: " + GL.GetProgramInfoLog(p));
        GL.DetachShader(p, v);
        GL.DetachShader(p, f);
        GL.DeleteShader(v);
        GL.DeleteShader(f);
        return p;
    }

    public void Dispose()
    {
        if (_diffuseTex != 0) GL.DeleteTexture(_diffuseTex);
        if (_normalTex != 0) GL.DeleteTexture(_normalTex);
        if (_vbo != 0) GL.DeleteBuffer(_vbo);
        if (_ebo != 0) GL.DeleteBuffer(_ebo);
        if (_vao != 0) GL.DeleteVertexArray(_vao);
        if (_program != 0) GL.DeleteProgram(_program);
        _initialized = false;
    }

    private const string VertexShaderSource = """
        #version 330 core
        layout(location=0) in vec3 aPos;
        layout(location=1) in vec3 aNormal;
        layout(location=2) in vec3 aTangent;
        layout(location=3) in vec2 aUv;

        uniform mat4 uModel;
        uniform mat4 uView;
        uniform mat4 uProj;
        out vec2 vUv;
        out mat3 vTbn;

        void main()
        {
            vec3 T = normalize(mat3(uModel) * aTangent);
            vec3 N = normalize(mat3(uModel) * aNormal);
            vec3 B = normalize(cross(N, T));
            vTbn = mat3(T, B, N);
            vUv = aUv;
            gl_Position = uProj * uView * uModel * vec4(aPos, 1.0);
        }
        """;

    private const string FragmentShaderSource = """
        #version 330 core
        in vec2 vUv;
        in mat3 vTbn;
        out vec4 FragColor;

        uniform sampler2D uDiffuseTex;
        uniform sampler2D uNormalTex;
        uniform vec3 uLightDir;

        void main()
        {
            vec3 albedo = texture(uDiffuseTex, vUv).rgb;
            vec3 nTex = texture(uNormalTex, vUv).rgb * 2.0 - 1.0;
            vec3 nWorld = normalize(vTbn * normalize(nTex));
            float ndotl = max(dot(nWorld, normalize(uLightDir)), 0.0);
            float shade = 0.35 + 0.65 * ndotl;
            FragColor = vec4(albedo * shade, 1.0);
        }
        """;
}
