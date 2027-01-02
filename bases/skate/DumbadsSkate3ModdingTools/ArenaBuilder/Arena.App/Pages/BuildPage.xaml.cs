using System.Collections.Concurrent;
using System.Globalization;
using System.IO;
using System.Numerics;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using Arena.Build;
using Arena.Format;
using Arena.Glb;
using Microsoft.Win32;

namespace Arena.App.Pages;

public partial class BuildPage : UserControl
{
    private readonly ConcurrentQueue<string> _pending = new();
    private readonly DispatcherTimer _logTimer;
    private CancellationTokenSource? _cts;

    public BuildPage()
    {
        InitializeComponent();

        var saved = FolderPathSettings.Load();
        if (!string.IsNullOrWhiteSpace(saved.GlbFolder)) SceneFolderBox.Text = saved.GlbFolder;
        if (!string.IsNullOrWhiteSpace(saved.DistOutputFolder)) DistOutputBox.Text = saved.DistOutputFolder;
        SceneFolderBox.TextChanged += (_, _) => SavePaths();
        DistOutputBox.TextChanged += (_, _) => SavePaths();

        _logTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
        _logTimer.Tick += (_, _) => FlushLog();
        _logTimer.Start();

        SyncNavPowerEnabled();
    }

    private void SavePaths() =>
        new FolderPathSettings { GlbFolder = SceneFolderBox.Text, DistOutputFolder = DistOutputBox.Text }.Save();

    private static string DonotRemoveDir =>
        Path.Combine(AppContext.BaseDirectory, "DONOTREMOVE");

    private void BrowseScene_Click(object sender, RoutedEventArgs e) => BrowseInto(SceneFolderBox);
    private void BrowseDist_Click(object sender, RoutedEventArgs e) => BrowseInto(DistOutputBox);

    private static void BrowseInto(TextBox box)
    {
        var dlg = new OpenFolderDialog { Multiselect = false };
        if (Directory.Exists(box.Text)) dlg.InitialDirectory = box.Text;
        if (dlg.ShowDialog() == true)
            box.Text = dlg.FolderName;
    }

    private void Platform_Changed(object sender, SelectionChangedEventArgs e) { }
    private void CpresOnly_Changed(object sender, RoutedEventArgs e) => SyncNavPowerEnabled();

    // NavPower rides the cSim pipeline; disable when cPres-only (no collision output).
    private void SyncNavPowerEnabled()
    {
        if (EmitNavPowerCheck == null || CpresOnlyCheck == null) return;
        EmitNavPowerCheck.IsEnabled = CpresOnlyCheck.IsChecked != true;
    }

    private TileBuildOptions GetTileBuildOptions()
    {
        var synth = NormalSynthSettingsStore.Get();
        return new TileBuildOptions
        {
            GlobalOnly = GlobalOnlyCheck.IsChecked == true,
            CPresOnly = CpresOnlyCheck.IsChecked == true,
            CSimOnly = CsimOnlyCheck.IsChecked == true,
            EmitNavPower = EmitNavPowerCheck.IsChecked == true && CpresOnlyCheck.IsChecked != true,
            TargetPlatform = PlatformCombo.SelectedIndex == 1 ? ArenaPlatform.Xbox360 : ArenaPlatform.Ps3,
            NormalSynthStrength = synth.Strength,
            NormalSynthLevel = synth.Level,
            NormalSynthBlurSharp = synth.BlurSharp,
        };
    }

    private async void Build_Click(object sender, RoutedEventArgs e)
    {
        string sceneFolder = SceneFolderBox.Text.Trim();
        string distOutputDir = DistOutputBox.Text.Trim();
        string mapName = MapNameBox.Text.Trim();
        if (mapName.StartsWith("DIST_", StringComparison.OrdinalIgnoreCase)) mapName = mapName[5..];

        if (string.IsNullOrWhiteSpace(sceneFolder) || !Directory.Exists(sceneFolder)) { Log("Select a valid scene folder (GLBs + JSONs)."); return; }
        if (string.IsNullOrWhiteSpace(distOutputDir) || !Directory.Exists(distOutputDir)) { Log("Select a valid DIST output folder."); return; }
        if (string.IsNullOrWhiteSpace(mapName)) { Log("Enter a map name."); return; }

        string donotRemove = DonotRemoveDir;
        string streamTool = Path.Combine(donotRemove, DistPackRunner.StreamToolExeName);
        if (!Directory.Exists(donotRemove)) { Log($"DONOTREMOVE folder not found: {donotRemove}"); return; }
        if (!File.Exists(streamTool)) { Log($"Stream File Tool.exe not found: {streamTool}"); return; }

        var options = GetTileBuildOptions();
        if (mapName.Contains("_Proxy", StringComparison.OrdinalIgnoreCase))
            options = options with { FolderSuffix = "_proxy" };

        bool buildBig = BuildBigToggle.IsChecked == true;
        Vector3 spawn = ParseSpawn(SpawnBox.Text);
        string locator = LocatorBox.Text.Trim();
        string distRoot = Path.Combine(distOutputDir, "DIST_" + mapName);

        LogBox.Clear();
        BuildButton.IsEnabled = false;
        CancelButton.IsEnabled = true;
        _cts = new CancellationTokenSource();
        var ct = _cts.Token;

        try
        {
            await Task.Run(() =>
            {
                Directory.CreateDirectory(distRoot);

                // 1) PSGs/RX2 into the DIST (DMO_*.glb become dropper objects inside TileBuildPipeline).
                var glbs = Directory.GetFiles(sceneFolder, "*.glb", SearchOption.TopDirectoryOnly)
                    .OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToArray();
                var bins = Directory.GetFiles(sceneFolder, "*.bin", SearchOption.TopDirectoryOnly);
                if (glbs.Length == 0 && bins.Length == 0) { Log("No .glb or .bin files in the scene folder."); return; }
                if (glbs.Length == 0) Log($"No .glb files, {bins.Length} .bin — AIPath-only pass.");
                Log("Building PSGs…");
                TileBuildPipeline.Build(sceneFolder, distRoot, glbs, options, 1f, Log, ct);
                if (ct.IsCancellationRequested) return;

                // 2) Pack the DIST to stream (.xsf/.psf + XML).
                Log("Packing to DIST…");
                DistPackRunner.Run(distRoot, distRoot, donotRemove, streamTool, mapName, options,
                    deleteUnpackedAfterPack: true, Log, ct);
                if (ct.IsCancellationRequested) return;

                // 3) DMO bank + deployable .big (Xbox 360 dropper delivery).
                if (options.TargetPlatform == ArenaPlatform.Xbox360)
                {
                    Log("Staging DMO bank…");
                    DistPackRunner.StageAndPackDmoBank(distRoot, mapName, donotRemove, streamTool,
                        options.TargetPlatform, Log, ct);
                    if (buildBig && !ct.IsCancellationRequested)
                    {
                        Log("Packing deployable .big…");
                        var export = Arena.Scene.DmoDlcExporter.Export(distRoot, distOutputDir, mapName, spawn,
                            string.IsNullOrWhiteSpace(locator) ? null : locator, "Maps", Log);
                        if (export.Ok && export.BigPath != null) Log($"Deployable DLC: {export.BigPath}");
                        else if (!export.Ok) Log("DLC .big FAILED — see diagnostics above.");
                    }
                }
                else if (buildBig)
                {
                    Log("Note: deployable .big is Xbox 360 only; DIST built, .big skipped (platform = PS3).");
                }

                BuildMemory.TryCompactManagedHeap();
                Log("Done.");
            }, ct);
        }
        catch (OperationCanceledException) { Log("Build cancelled."); }
        catch (Exception ex) { Log("Error: " + ex.Message); }
        finally
        {
            _cts?.Dispose();
            _cts = null;
            CancelButton.IsEnabled = false;
            BuildButton.IsEnabled = true;
        }
    }

    private void Cancel_Click(object sender, RoutedEventArgs e)
    {
        _cts?.Cancel();
        CancelButton.IsEnabled = false;
        Log("Cancellation requested…");
    }

    private static Vector3 ParseSpawn(string text)
    {
        var p = (text ?? "").Split(',');
        if (p.Length == 3 &&
            float.TryParse(p[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var x) &&
            float.TryParse(p[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var y) &&
            float.TryParse(p[2], NumberStyles.Float, CultureInfo.InvariantCulture, out var z))
            return new Vector3(x, y, z);
        return Vector3.Zero;
    }

    private void Log(string message) => _pending.Enqueue(message);

    private void FlushLog()
    {
        if (_pending.IsEmpty) return;
        var sb = new System.Text.StringBuilder();
        while (_pending.TryDequeue(out var line))
            sb.AppendLine(line);
        if (sb.Length == 0) return;
        LogBox.AppendText(sb.ToString());
        LogBox.ScrollToEnd();
    }
}
