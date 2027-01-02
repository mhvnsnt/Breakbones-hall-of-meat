using AnimVltBuilder;
using DlcBuilder.Modules;
using DlcBuilder.Modules.Packing;

// AnimVltBuilder — smallest possible Skate 3 animation DLC.
//
// Takes one or more RAW gesture .abin clips (cac_male_<name>.abin) and emits a
// minimal cac_body vault + the clips, packed into a drop-in DLC for BOTH
// PS3 (custom_<slug>.big.edat) and Xbox 360 (Content-tree .big + .header).
//
// Usage:
//   AnimVltBuilder --out <dir> [--name <pkg>] [--display "Name"]
//                  [--platform ps3|x360|both] <clip1.abin> [clip2.abin ...]
//   AnimVltBuilder --out <dir> --abin <clip.abin> [--abin <clip.abin> ...]
//
// Defaults: --platform both. --name derived from the first clip. --out required.

static int Fail(string msg)
{
    Console.Error.WriteLine($"error: {msg}");
    Console.Error.WriteLine();
    PrintUsage();
    return 1;
}

static void PrintUsage()
{
    Console.WriteLine("AnimVltBuilder — minimal Skate 3 gesture-animation DLC builder");
    Console.WriteLine();
    Console.WriteLine("  AnimVltBuilder --out <dir> [--name <pkg>] [--display \"Name\"]");
    Console.WriteLine("                 [--platform ps3|x360|both] <cac_male_<name>.abin> [more.abin ...]");
    Console.WriteLine();
    Console.WriteLine("  Clips follow the cac_male_<name>.abin convention (key=<name>).");
    Console.WriteLine("  A sibling cac_female_<name>.abin is auto-paired when present.");
}

var abinPaths = new List<string>();
string? outDir = null;
string? packageName = null;
string? displayName = null;
string platform = "both";
// per-gesture display names for a multi-gesture pack: key -> "Nice Name"
var gestureNames = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

for (int i = 0; i < args.Length; i++)
{
    string a = args[i];
    switch (a)
    {
        case "--out" or "-o":
            if (++i >= args.Length) return Fail("--out needs a directory");
            outDir = args[i];
            break;
        case "--name" or "-n":
            if (++i >= args.Length) return Fail("--name needs a value");
            packageName = args[i];
            break;
        case "--display" or "-d":
            if (++i >= args.Length) return Fail("--display needs a value");
            displayName = args[i];
            break;
        case "--gname":   // per-gesture display name: --gname key=Nice Name
            if (++i >= args.Length) return Fail("--gname needs key=Name");
            {
                int eq = args[i].IndexOf('=');
                if (eq <= 0) return Fail($"--gname must be key=Name, got '{args[i]}'");
                gestureNames[args[i][..eq].Trim()] = args[i][(eq + 1)..].Trim();
            }
            break;
        case "--platform" or "-p":
            if (++i >= args.Length) return Fail("--platform needs ps3|x360|both");
            platform = args[i].ToLowerInvariant();
            break;
        case "--abin":
            if (++i >= args.Length) return Fail("--abin needs a path");
            abinPaths.Add(args[i]);
            break;
        case "-h" or "--help" or "/?":
            PrintUsage();
            return 0;
        default:
            if (a.StartsWith('-')) return Fail($"unknown option: {a}");
            abinPaths.Add(a);
            break;
    }
}

if (outDir is null) return Fail("--out <dir> is required");
if (abinPaths.Count == 0) return Fail("provide at least one .abin clip");
if (platform is not ("ps3" or "x360" or "both")) return Fail($"--platform must be ps3|x360|both, got '{platform}'");

var diags = new List<string>();
var gestures = GestureVaultBuilder.ResolveGestures(abinPaths, diags);
foreach (string d in diags) Console.WriteLine(d);

if (gestures.Count == 0) return Fail("no valid gestures resolved from the given clips");

// Package name (slug): explicit --name, else derived from the first gesture key.
packageName ??= $"dlc_{gestures[0].Key}_anims";
string slug = new string(packageName.ToLowerInvariant().Where(c => char.IsLetterOrDigit(c) || c == '_').ToArray());
if (slug.Length == 0) slug = "dlc_anims";
displayName ??= slug;

Console.WriteLine();
Console.WriteLine($"package : {slug}");
Console.WriteLine($"gestures: {gestures.Count}");
Console.WriteLine($"platform: {platform}");
Console.WriteLine();

// Attach each gesture's picker display name (explicit --gname, else the key) so the
// vault builder can bake it into the .bin string pool. That string is already in
// guest memory when the vault loads, so the recomp shows it in the CAC picker
// without any runtime allocation (it points the item-text at vaultBase+nameOffset).
gestures = gestures
    .Select(g => g with { DisplayName = gestureNames.TryGetValue(g.Key, out string? nm) ? nm : g.Key })
    .ToList();

// Build the shared staging tree once (vlt/bin/abin are platform-identical).
string stagingRoot = Path.Combine(outDir, "_staging");
if (Directory.Exists(stagingRoot)) Directory.Delete(stagingRoot, recursive: true);
Directory.CreateDirectory(stagingRoot);

GestureVaultBuilder.BuildResult build = GestureVaultBuilder.Build(stagingRoot, slug, gestures);
foreach (string d in build.Diagnostics) Console.WriteLine("  " + d);

// Emit a scannable gesture manifest into the big so the recomp can enumerate the
// DLC's gestures (each cac_body key hash) and show their display name in the CAC
// picker. One line per gesture: "GEST|<key>|<hexhash>|<display>\n" (ASCII, so the
// recomp's front-of-big byte scan finds it). display is package-level (--display).
{
    string manifestPath = Path.Combine(stagingRoot, "data", "gesturemanifest.txt");
    var offByKey = build.Offsets.ToDictionary(o => o.Key, StringComparer.OrdinalIgnoreCase);
    var mb = new System.Text.StringBuilder();
    foreach (GestureVaultBuilder.GestureInput g in gestures)
    {
        ulong h = DlcBuilder.Builders.Lookup8Hashing.Hash(g.Key);
        string gname = g.DisplayName ?? g.Key;
        // GEST|<key>|<hexhash>|<display>|<layoutOffHex>|<nameOffHex>
        // layoutOff/nameOff let the recomp recover the vault base + point the picker
        // name at the display string baked into the .bin (already in guest memory).
        offByKey.TryGetValue(g.Key, out GestureVaultBuilder.GestureOffsets? off);
        mb.Append("GEST|").Append(g.Key).Append('|').Append(h.ToString("x16"))
          .Append('|').Append(gname)
          .Append('|').Append((off?.LayoutOffset ?? 0u).ToString("x"))
          .Append('|').Append((off?.NameOffset ?? 0u).ToString("x"))
          .Append('\n');
    }
    File.WriteAllText(manifestPath, mb.ToString());
    Console.WriteLine($"  wrote gesturemanifest.txt ({gestures.Count} gesture(s))");
}

// Emit the FE language pack so the CAC picker name (a HALID baked into the vault
// .bin, "ID_GESTURE_<KEY>") resolves to the display text through the game's FE
// LocalizerManager -- the same path stock gesture names use. The engine scans
// data/fe/languages/english/LANGUAGE_English_*.BIN across all mounted bigs and
// merges them, so shipping ours here registers our HALIDs. Histogram companion is
// a fixed blob the FE lang path expects alongside.
{
    var langEntries = gestures
        .Select(g => (HalId: GestureVaultBuilder.GestureHalId(g.Key), Display: g.DisplayName ?? g.Key))
        .ToList();
    byte[] langBin = DlcBuilder.Modules.FeLang.FeEnglishLanguageBin.BuildFromEntries(slug, langEntries);
    byte[] histBin = DlcBuilder.Modules.FeLang.FeEnglishHistogramBin.Build();
    string feLangDir = Path.Combine(stagingRoot, "data", "fe", "languages", "english");
    Directory.CreateDirectory(feLangDir);
    File.WriteAllBytes(Path.Combine(feLangDir, $"LANGUAGE_English_{slug}_skate3ng-{slug}.BIN"), langBin);
    File.WriteAllBytes(Path.Combine(feLangDir, $"LANGUAGE_English_HISTOGRAM_skate3ng-{slug}.BIN"), histBin);
    Console.WriteLine($"  wrote FE lang pack ({langEntries.Count} name(s), {langBin.Length}B + histogram {histBin.Length}B)");
    foreach (var e in langEntries) Console.WriteLine($"    {e.HalId} -> \"{e.Display}\"");
}
Console.WriteLine();

// Pack per requested platform. BigFilePacker walks <stagingRoot>/data/* and
// produces the platform-appropriate package.
bool anyFail = false;

void PackOne(string label, string root, PlatformProfile profile)
{
    Console.WriteLine($"[{label}] packing -> {root}");
    Directory.CreateDirectory(root);
    BigFilePacker.PackResult r = BigFilePacker.Pack(stagingRoot, root, slug, profile, displayName);
    foreach (string d in r.Diagnostics) Console.WriteLine("  " + d);
    if (!r.Success) { anyFail = true; Console.Error.WriteLine($"[{label}] FAILED"); }
    else Console.WriteLine($"[{label}] OK -> {r.OutputBigEdatPath}");
    Console.WriteLine();
}

if (platform is "ps3" or "both")
    PackOne("PS3", Path.Combine(outDir, "ps3"), PlatformProfile.Ps3);
if (platform is "x360" or "both")
    PackOne("X360", Path.Combine(outDir, "x360"), PlatformProfile.Xbox360);

if (anyFail) return 1;

Console.WriteLine("done.");
Console.WriteLine($"staging tree kept at: {stagingRoot}");
return 0;
