using System.Drawing;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Arena.App.Rendering;
using Arena.Texture;
using Microsoft.Win32;

namespace Arena.App.Pages;

public partial class NormalMapPage : UserControl
{
    private const int CubeSize = 640;
    private readonly GlOffscreenRenderer _gl = new();
    private readonly DispatcherTimer _debounce;
    private WriteableBitmap? _cubeBmp;
    private byte[]? _diffuseBytes;
    private bool _loading;

    private float _yaw = 0.7f, _pitch = 0.4f;
    private bool _dragging;
    private System.Windows.Point _lastPos;

    public NormalMapPage()
    {
        InitializeComponent();

        _debounce = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(120) };
        _debounce.Tick += (_, _) => { _debounce.Stop(); Rebuild(); };

        _loading = true;
        var s = NormalSynthSettingsStore.Get();
        StrengthSlider.Value = s.Strength;
        LevelSlider.Value = s.Level;
        BlurSlider.Value = s.BlurSharp;
        UpdateValueLabels();
        _loading = false;

        Unloaded += (_, _) => _gl.Dispose();
    }

    private DerivedTextureGenerator.NormalSynthSettings CurrentSettings()
    {
        var d = DerivedTextureGenerator.DefaultNormalSettings;
        return new DerivedTextureGenerator.NormalSynthSettings(
            (float)StrengthSlider.Value, (float)LevelSlider.Value, (float)BlurSlider.Value,
            d.MaxWidth, d.MaxHeight, d.MinTangentSpaceZ);
    }

    private void UpdateValueLabels()
    {
        StrengthValue.Text = StrengthSlider.Value.ToString("0.00");
        LevelValue.Text = LevelSlider.Value.ToString("0.0");
        BlurValue.Text = BlurSlider.Value.ToString("0.00");
    }

    private void Load_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Filter = "Images (*.png;*.jpg;*.jpeg;*.bmp)|*.png;*.jpg;*.jpeg;*.bmp|All files (*.*)|*.*"
        };
        if (dlg.ShowDialog() != true) return;
        try
        {
            _diffuseBytes = File.ReadAllBytes(dlg.FileName);
            DiffuseImage.Source = BitmapFromBytes(_diffuseBytes);
            StatusText.Text = Path.GetFileName(dlg.FileName);
            Rebuild();
        }
        catch (Exception ex) { StatusText.Text = "Load failed: " + ex.Message; }
    }

    private void Slider_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_loading) return;
        UpdateValueLabels();
        _debounce.Stop();
        _debounce.Start();
    }

    private void Rebuild()
    {
        if (_diffuseBytes == null) return;
        try
        {
            byte[] normalPng = DerivedTextureGenerator.GenerateNormalMapPngFromImage(_diffuseBytes, CurrentSettings());
            NormalImage.Source = BitmapFromBytes(normalPng);

            using var dBmp = new Bitmap(new MemoryStream(_diffuseBytes));
            using var nBmp = new Bitmap(new MemoryStream(normalPng));
            _gl.SetTextures(dBmp, nBmp);
            RenderCube();
        }
        catch (Exception ex) { StatusText.Text = "Synth failed: " + ex.Message; }
    }

    private void RenderCube()
    {
        if (!_gl.HasTextures) return;
        byte[] bgra = _gl.Render(CubeSize, CubeSize, _yaw, _pitch);

        // GL is bottom-up; flip rows into a top-down buffer for WPF.
        int stride = CubeSize * 4;
        var flipped = new byte[bgra.Length];
        for (int y = 0; y < CubeSize; y++)
            Array.Copy(bgra, (CubeSize - 1 - y) * stride, flipped, y * stride, stride);

        _cubeBmp ??= new WriteableBitmap(CubeSize, CubeSize, 96, 96, PixelFormats.Bgra32, null);
        _cubeBmp.WritePixels(new Int32Rect(0, 0, CubeSize, CubeSize), flipped, stride, 0);
        CubeImage.Source = _cubeBmp;
    }

    private void Reset_Click(object sender, RoutedEventArgs e)
    {
        var d = DerivedTextureGenerator.DefaultNormalSettings;
        _loading = true;
        StrengthSlider.Value = d.Strength;
        LevelSlider.Value = d.Level;
        BlurSlider.Value = d.BlurSharp;
        UpdateValueLabels();
        _loading = false;
        Rebuild();
    }

    private void Save_Click(object sender, RoutedEventArgs e)
    {
        NormalSynthSettingsStore.Save(CurrentSettings());
        StatusText.Text = "Settings saved — the Build tab will use these for normal synthesis.";
    }

    private void Cube_MouseDown(object sender, MouseButtonEventArgs e)
    {
        _dragging = true;
        _lastPos = e.GetPosition(CubeImage);
        CubeImage.CaptureMouse();
    }

    private void Cube_MouseMove(object sender, MouseEventArgs e)
    {
        if (!_dragging) return;
        var p = e.GetPosition(CubeImage);
        _yaw += (float)(p.X - _lastPos.X) * 0.01f;
        _pitch += (float)(p.Y - _lastPos.Y) * 0.01f;
        _pitch = Math.Clamp(_pitch, -1.5f, 1.5f);
        _lastPos = p;
        RenderCube();
    }

    private void Cube_MouseUp(object sender, MouseButtonEventArgs e)
    {
        _dragging = false;
        CubeImage.ReleaseMouseCapture();
    }

    private void Cube_MouseWheel(object sender, MouseWheelEventArgs e)
    {
        _gl.AdjustZoom(-0.35f * (e.Delta / 120f));
        RenderCube();
    }

    private static BitmapImage BitmapFromBytes(byte[] bytes)
    {
        var bi = new BitmapImage();
        bi.BeginInit();
        bi.CacheOption = BitmapCacheOption.OnLoad;
        bi.StreamSource = new MemoryStream(bytes);
        bi.EndInit();
        bi.Freeze();
        return bi;
    }
}
