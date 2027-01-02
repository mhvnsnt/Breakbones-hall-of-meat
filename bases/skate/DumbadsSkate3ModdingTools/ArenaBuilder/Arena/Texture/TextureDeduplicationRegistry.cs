using Arena.Format;
using Arena.Texture.Dds;
using Arena.Platforms.Xbox;
using System.Collections.Concurrent;
using System.IO.Hashing;

namespace Arena.Texture;

//
// Global texture registry: dedupes identical texture payloads during export, keyed by hash of the
// final DDS payload (identical payloads share one PSG). Lightmaps aren't forced unique; they dedupe
// naturally when lighting is identical.
//
// Also owns the per-build encode-once cache (GetOrEncode): byte-identical source images under the
// same flags reuse one parsed DdsTextureInput, so BCn encode runs at most once per source/flag combo
// even when the same texture goes into many cPres tiles under per-tile dedup scopes.
//
public sealed class TextureDeduplicationRegistry
{
    private readonly ConcurrentDictionary<string, GlobalTexture> _texturesByKey = new(StringComparer.Ordinal);
    private readonly object _listLock = new();
    private readonly List<GlobalTexture> _globalTextures = new();
    //
    // Encode-once cache: hash(sourceBytes) + encoding flags to parsed DDS. Lazy with
    // execution-and-publication safety so concurrent callers never run BCn more than once per key.
    // Cleared by ReleaseExportedPayloadBytes at end of build.
    //
    private readonly ConcurrentDictionary<string, Lazy<DdsTextureInput>> _encodedSourceCache = new(StringComparer.Ordinal);
    private readonly Action<string>? _log;
    private readonly ArenaPlatform _platform;
    private int _nextIndex;
    private long _encodeCacheHits;
    private long _encodeCacheMisses;

    public TextureDeduplicationRegistry(Action<string>? log = null, ArenaPlatform platform = ArenaPlatform.Ps3)
    {
        _log = log;
        _platform = platform;
    }

    // Target platform for emitted texture arenas (PS3 .psg / Xbox 360 .rx2).
    public ArenaPlatform Platform => _platform;

    // File extension for the target platform.
    public string PsgExtension => _platform == ArenaPlatform.Xbox360 ? ".rx2" : ".psg";

    //
    // Composes and writes the texture arena for the target platform, serialized per output path.
    // X360 re-tiles into Xenos layout via TextureRX2Composer; PS3 uses TexturePsgComposer.
    //
    private void ComposeAndWritePsg(DdsTextureInput ddsInput, ulong guid, string psgPath)
    {
        ArenaSpec spec = _platform == ArenaPlatform.Xbox360
            ? TextureRX2Composer.Compose(ddsInput, guid)
            : TexturePsgComposer.Compose(ddsInput, guid);
        object pathLock = _pathLocks.GetOrAdd(psgPath, _ => new object());
        lock (pathLock)
        {
            using var fs = File.Create(psgPath);
            GeneralArenaBuilder.Write(spec, fs, _platform);
        }
    }

    // Encode cache hits: BCn encodes skipped because a matching source was already encoded this build.
    public long EncodeCacheHits => Interlocked.Read(ref _encodeCacheHits);

    // Unique encode results in the cache (one per source/flag combo).
    public long EncodeCacheMisses => Interlocked.Read(ref _encodeCacheMisses);

    //
    // Parsed DDS for a source image, encoded on first use and cached. Calls with byte-identical
    // encodedImageBytes and identical flags return the cached DdsTextureInput without re-running BCn.
    //
    // Biggest tile-build speedup: a base texture referenced by N cPres tiles under per-tile scopes
    // used to run ConvertToDds N times for N byte-identical payloads. Now we encode once; per-tile
    // RegisterOrReuse calls compose+write distinct PSGs from the same parsed bytes.
    //
    // encodedImageBytes: Source image bytes (PNG/JPG/DDS).
    // sourceIsDds: True when encodedImageBytes is already DDS (skips BCn encode entirely).
    // generateMipMaps: Whether the BCn encode should generate a mip chain.
    // preserveAlpha: When true, encode as BC3 (DXT5); otherwise BC1 (DXT1).
    // forceOpaqueAlpha: Discard source alpha before encoding (used for normal channels).
    // reduceBc1NormalArtifacts: Slow but high-quality BC1 path used when encoding normals.
    public DdsTextureInput GetOrEncode(
        byte[] encodedImageBytes,
        bool sourceIsDds,
        bool generateMipMaps,
        bool preserveAlpha,
        bool forceOpaqueAlpha,
        bool reduceBc1NormalArtifacts,
        int? maxDimension = null)
    {
        if (encodedImageBytes == null || encodedImageBytes.Length == 0)
            throw new ArgumentException("Image bytes are required.", nameof(encodedImageBytes));

        // xxHash128: non-cryptographic process-local cache key, never persisted. ~10-20x faster than
        // SHA256 on multi-MB PNG/DDS payloads; a 128-bit collision within one build is negligible.
        // 16-byte hash = 32-char hex, same string-key shape as before.
        Span<byte> hash = stackalloc byte[16];
        XxHash128.Hash(encodedImageBytes, hash);
        string srcHashHex = Convert.ToHexString(hash);
        string sizeTag = maxDimension is int md && md > 0 ? $"|s={md}" : "";
        string key = sourceIsDds
            ? "dds|" + srcHashHex + sizeTag
            : $"img|{srcHashHex}|m={(generateMipMaps ? 1 : 0)}|a={(preserveAlpha ? 1 : 0)}|o={(forceOpaqueAlpha ? 1 : 0)}|n={(reduceBc1NormalArtifacts ? 1 : 0)}{sizeTag}";

        bool createdNewLazy = false;
        var lazy = _encodedSourceCache.GetOrAdd(key, _ =>
        {
            createdNewLazy = true;
            return new Lazy<DdsTextureInput>(() =>
            {
                Interlocked.Increment(ref _encodeCacheMisses);
                if (sourceIsDds && maxDimension is null)
                    return DdsReader.Read(encodedImageBytes);

                byte[] ddsBytes = ImageToDdsConverter.ConvertToDds(
                    encodedImageBytes,
                    generateMipMaps,
                    preserveAlpha,
                    forceOpaqueAlpha,
                    reduceBc1NormalArtifacts,
                    maxDimension);
                return DdsReader.Read(ddsBytes);
            }, LazyThreadSafetyMode.ExecutionAndPublication);
        });

        if (!createdNewLazy)
            Interlocked.Increment(ref _encodeCacheHits);

        return lazy.Value;
    }

    //
    // Dedupe key format: "scope|format|width|height|mipCount|payloadHashHex" when scope is non-empty,
    // else "format|width|height|mipCount|payloadHashHex". Keeps identical bytes with different
    // metadata from colliding.
    //
    //
    // scope isolates dedup namespaces: byte-identical payloads in different scopes get different keys,
    // GUIDs, and PSG files. TileBuildPipeline uses this for per-cPres-tile scoping: each
    // cPres_X_Y_high tile is a self-contained collection (mesh + textures), so identical content
    // across tiles gets a unique GUID per tile. Then the asset manager (cAssetStreamManager, ~31 bits
    // of HIDWORD entropy) never re-registers the same texture GUID from a sibling tile during a
    // load/unload/reload, which is what caused on-screen texture shuffling under shared-GUID schemes.
    //
    public static string BuildDedupeKey(
        byte ps3Format,
        int width,
        int height,
        int mipCount,
        byte[] payload,
        string? scope = null)
    {
        // xxHash128: same rationale as GetOrEncode, in-memory key, no crypto property needed, faster
        // on the multi-MB DDS payloads hashed per registered texture.
        Span<byte> hash = stackalloc byte[16];
        XxHash128.Hash(payload, hash);
        string hashHex = Convert.ToHexString(hash).ToLowerInvariant();
        string scopePrefix = string.IsNullOrEmpty(scope) ? "" : scope + "|";
        return $"{scopePrefix}{ps3Format:X2}|{width}|{height}|{mipCount}|{hashHex}";
    }

    private readonly ConcurrentDictionary<string, object> _pathLocks = new(StringComparer.OrdinalIgnoreCase);
    private readonly ConcurrentDictionary<string, byte> _writtenLogicalPaths = new(StringComparer.OrdinalIgnoreCase);
    private long _logicalWritesAttempted;
    private long _logicalWritesSkippedExists;

    // Number of WriteLogicalGuidPsg calls made.
    public long LogicalWritesAttempted => Interlocked.Read(ref _logicalWritesAttempted);

    // Number of logical-GUID PSG writes skipped because the same path was already written this build.
    public long LogicalWritesSkipped => Interlocked.Read(ref _logicalWritesSkippedExists);

    //
    // Logical-GUID write path. Caller passes a pre-computed logicalGuid (full-variant, bit 62 clear).
    // Idempotent per path within a build: re-emitting the same GUID into the same dir is a no-op.
    //
    public GlbTextureAutoBuilder.BuiltTexturePsg WriteLogicalGuidPsg(
        DdsTextureInput ddsInput,
        ulong logicalGuid,
        string channelName,
        string sourceImageName,
        string outputDirectory)
    {
        Interlocked.Increment(ref _logicalWritesAttempted);
        string psgPath = Path.Combine(outputDirectory, $"{logicalGuid:X16}{PsgExtension}");

        // Track first-writer per path to avoid redundant compose+write when the same logical GUID
        // is requested multiple times for the same directory (multiple meshes referencing the same
        // texture inside one cPres tile).
        if (!_writtenLogicalPaths.TryAdd(psgPath, 0))
        {
            Interlocked.Increment(ref _logicalWritesSkippedExists);
            return new GlbTextureAutoBuilder.BuiltTexturePsg(
                channelName,
                sourceImageName,
                ddsInput.Width,
                ddsInput.Height,
                logicalGuid,
                psgPath);
        }

        ComposeAndWritePsg(ddsInput, logicalGuid, psgPath);

        return new GlbTextureAutoBuilder.BuiltTexturePsg(
            channelName,
            sourceImageName,
            ddsInput.Width,
            ddsInput.Height,
            logicalGuid,
            psgPath);
    }

    //
    // Registers a texture or reuses an existing one with identical payload (and matching scope).
    // Returns the BuiltTexturePsg; writes the PSG file only when the texture is new in this scope.
    //
    // ddsInput: Parsed DDS (payload is the final exported bytes).
    // channelName: Channel name for logging (e.g. diffuse, normal).
    // sourceImageName: Source image name for logging.
    // outputDirectory: Directory to write PSG when texture is new.
    // scope:
    // Dedup scope. Identical payloads dedupe only within the same scope. The tile builder gives each
    // cPres tile its own GUID-set so the engine never re-registers the same GUID from sibling tiles.
    // null = global dedup (e.g. GlobalOnly mode).
    //
    public GlbTextureAutoBuilder.BuiltTexturePsg RegisterOrReuse(
        DdsTextureInput ddsInput,
        string channelName,
        string sourceImageName,
        string outputDirectory,
        string? scope = null)
    {
        string key = BuildDedupeKey(
            ddsInput.Ps3Format,
            ddsInput.Width,
            ddsInput.Height,
            ddsInput.MipCount,
            ddsInput.Payload,
            scope);

        if (_texturesByKey.TryGetValue(key, out var existing))
        {
            _log?.Invoke($"[TextureDeduper] Duplicate texture detected. Source: {sourceImageName}. Reusing texture index {existing.Index} (GUID 0x{existing.Guid:X16}).");
            string resultPath = existing.PsgPath;
            string targetPath = Path.Combine(outputDirectory, $"{existing.Guid:X16}{PsgExtension}");
            string existingDir = Path.GetFullPath(Path.GetDirectoryName(resultPath) ?? "");
            string targetDir = Path.GetFullPath(outputDirectory);
            if (!string.Equals(existingDir, targetDir, StringComparison.OrdinalIgnoreCase) && File.Exists(resultPath))
            {
                Directory.CreateDirectory(outputDirectory);
                File.Copy(resultPath, targetPath, overwrite: true);
                resultPath = targetPath;
            }
            return new GlbTextureAutoBuilder.BuiltTexturePsg(
                channelName,
                sourceImageName,
                existing.Width,
                existing.Height,
                existing.Guid,
                resultPath);
        }

        ulong guid = TextureGuidStrategy.KeyToGuid(key);
        string psgPath = Path.Combine(outputDirectory, $"{guid:X16}{PsgExtension}");

        var globalTex = new GlobalTexture
        {
            Index = Interlocked.Increment(ref _nextIndex) - 1,
            Key = key,
            Guid = guid,
            PsgPath = psgPath,
            Width = ddsInput.Width,
            Height = ddsInput.Height,
            MipCount = ddsInput.MipCount,
            Format = ddsInput.Ps3Format,
            DdsInput = ddsInput
        };

        if (!_texturesByKey.TryAdd(key, globalTex))
        {
            var raced = _texturesByKey[key];
            _log?.Invoke($"[TextureDeduper] Duplicate texture detected (race). Source: {sourceImageName}. Reusing texture index {raced.Index} (GUID 0x{raced.Guid:X16}).");
            string resultPath = raced.PsgPath;
            string targetPath = Path.Combine(outputDirectory, $"{raced.Guid:X16}{PsgExtension}");
            string existingDir = Path.GetFullPath(Path.GetDirectoryName(resultPath) ?? "");
            string targetDir = Path.GetFullPath(outputDirectory);
            if (!string.Equals(existingDir, targetDir, StringComparison.OrdinalIgnoreCase) && File.Exists(resultPath))
            {
                Directory.CreateDirectory(outputDirectory);
                File.Copy(resultPath, targetPath, overwrite: true);
                resultPath = targetPath;
            }
            return new GlbTextureAutoBuilder.BuiltTexturePsg(
                channelName,
                sourceImageName,
                raced.Width,
                raced.Height,
                raced.Guid,
                resultPath);
        }

        lock (_listLock)
        {
            _globalTextures.Add(globalTex);
        }

        ComposeAndWritePsg(ddsInput, guid, psgPath);

        return new GlbTextureAutoBuilder.BuiltTexturePsg(
            channelName,
            sourceImageName,
            ddsInput.Width,
            ddsInput.Height,
            guid,
            psgPath);
    }

    // Total unique textures registered.
    public int UniqueCount => _texturesByKey.Count;

    //
    // Releases retained DDS payload bytes once PSG files are on disk and clears the encode-once cache.
    // Call at end of a large build so the process doesn't keep hundreds of MB to GB of texture alive.
    //
    public void ReleaseExportedPayloadBytes()
    {
        lock (_listLock)
        {
            foreach (var gt in _globalTextures)
                gt.DdsInput.ReleasePayloadBytes();
        }
        // Encode cache may hold the only refs to DdsTextureInputs that came from the logical-GUID
        // pathway (no entry in _globalTextures). Release their payload bytes before clearing.
        foreach (var lazy in _encodedSourceCache.Values)
        {
            if (lazy.IsValueCreated)
                lazy.Value.ReleasePayloadBytes();
        }
        _encodedSourceCache.Clear();
        _writtenLogicalPaths.Clear();
    }

    private sealed class GlobalTexture
    {
        public int Index { get; init; }
        public string Key { get; init; } = "";
        public ulong Guid { get; init; }
        public string PsgPath { get; init; } = "";
        public int Width { get; init; }
        public int Height { get; init; }
        public int MipCount { get; init; }
        public byte Format { get; init; }
        public DdsTextureInput DdsInput { get; init; } = null!;
    }
}
