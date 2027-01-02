using System.Drawing;
using OpenTK.Graphics.OpenGL4;
using OpenTK.Mathematics;
using OpenTK.Windowing.Desktop;

namespace Arena.App.Rendering;

/// <summary>
/// Renders <see cref="CubeGlRenderer"/> into an offscreen framebuffer via a hidden GLFW GL context and
/// reads the pixels back as BGRA. Used instead of GLWpfControl because this machine's WPF runs in software
/// mode (no D3D interop) — so GL is rendered separately and the result shown as a plain WPF bitmap.
/// </summary>
public sealed class GlOffscreenRenderer : IDisposable
{
    private NativeWindow? _win;
    private CubeGlRenderer? _cube;
    private int _fbo, _colorTex, _depthRbo, _w, _h;

    public bool HasTextures => _cube?.HasTextures ?? false;
    public (int W, int H) Size => (_w, _h);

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
                Title = "arena-offscreen",
            });
            _win.Context.MakeCurrent();
            _cube = new CubeGlRenderer();
            _cube.Initialize();
            _w = 0; _h = 0;
        }
        _win.Context.MakeCurrent();
        if (w != _w || h != _h)
        {
            _w = w; _h = h;
            BuildFbo();
            _cube!.Resize(w, h);
        }
    }

    private void BuildFbo()
    {
        if (_fbo == 0) _fbo = GL.GenFramebuffer();
        if (_colorTex == 0) _colorTex = GL.GenTexture();
        if (_depthRbo == 0) _depthRbo = GL.GenRenderbuffer();

        GL.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        GL.BindTexture(TextureTarget.Texture2D, _colorTex);
        GL.TexImage2D(TextureTarget.Texture2D, 0, PixelInternalFormat.Rgba8, _w, _h, 0,
            PixelFormat.Rgba, PixelType.UnsignedByte, IntPtr.Zero);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)TextureMinFilter.Linear);
        GL.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)TextureMagFilter.Linear);
        GL.FramebufferTexture2D(FramebufferTarget.Framebuffer, FramebufferAttachment.ColorAttachment0,
            TextureTarget.Texture2D, _colorTex, 0);

        GL.BindRenderbuffer(RenderbufferTarget.Renderbuffer, _depthRbo);
        GL.RenderbufferStorage(RenderbufferTarget.Renderbuffer, RenderbufferStorage.DepthComponent24, _w, _h);
        GL.FramebufferRenderbuffer(FramebufferTarget.Framebuffer, FramebufferAttachment.DepthAttachment,
            RenderbufferTarget.Renderbuffer, _depthRbo);

        GL.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
    }

    public void SetTextures(Bitmap diffuse, Bitmap normal)
    {
        Ensure(_w < 1 ? 480 : _w, _h < 1 ? 480 : _h);
        _win!.Context.MakeCurrent();
        _cube!.SetTextures(diffuse, normal);
    }

    public void AdjustZoom(float delta)
    {
        if (_win == null) return;
        _win.Context.MakeCurrent();
        _cube!.AdjustZoom(delta);
    }

    public void SetBackgroundGray(float gray)
    {
        if (_win == null) return;
        _win.Context.MakeCurrent();
        _cube!.SetBackgroundGray(gray);
    }

    /// <summary>Renders at w×h and returns BGRA bytes (GL bottom-up order; caller flips for WPF).</summary>
    public byte[] Render(int w, int h, float yaw, float pitch)
    {
        Ensure(w, h);
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, _fbo);
        GL.Viewport(0, 0, _w, _h);
        _cube!.Render(yaw, pitch);
        var px = new byte[_w * _h * 4];
        GL.ReadPixels(0, 0, _w, _h, PixelFormat.Bgra, PixelType.UnsignedByte, px);
        GL.BindFramebuffer(FramebufferTarget.Framebuffer, 0);
        return px;
    }

    public void Dispose()
    {
        if (_win == null) return;
        _win.Context.MakeCurrent();
        _cube?.Dispose();
        if (_fbo != 0) GL.DeleteFramebuffer(_fbo);
        if (_colorTex != 0) GL.DeleteTexture(_colorTex);
        if (_depthRbo != 0) GL.DeleteRenderbuffer(_depthRbo);
        _win.Dispose();
        _win = null;
    }
}
