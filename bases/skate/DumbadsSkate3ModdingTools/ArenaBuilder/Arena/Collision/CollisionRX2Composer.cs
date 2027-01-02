using Arena.Format;
using Arena.Collision;

// Xbox-only RX2 composer. lives under Arena.Platforms.Xbox even though it consumes Arena.Collision types.
namespace Arena.Platforms.Xbox;

//
// Xbox 360 (.rx2) sibling of CollisionPsgComposer. Collision data is cross-platform clean
// (docs/X360_Port_Deltas.md §7): same ArenaSpec works on both platforms, only the arena writer differs.
//
public static class CollisionRX2Composer
{
    // Composes the spec (delegates to CollisionPsgComposer.Compose).
    public static ArenaSpec? Compose(
        ICollisionInput input,
        float granularity,
        bool forceUncompressed,
        bool enableVertexSmoothing,
        bool weldVerticesBeforeClustering = true)
        => CollisionPsgComposer.Compose(input, granularity, forceUncompressed, enableVertexSmoothing, weldVerticesBeforeClustering);

    //
    // Composes and writes the collision arena as an X360 .rx2 file. false when input is empty (no triangles);
    // caller treats as "skip output", not error.
    //
    public static bool Write(
        ICollisionInput input,
        string outputPath,
        float granularity,
        bool forceUncompressed,
        bool enableVertexSmoothing,
        bool weldVerticesBeforeClustering = true)
    {
        if (string.IsNullOrWhiteSpace(outputPath))
            throw new ArgumentException("Output path is required.", nameof(outputPath));

        var spec = Compose(input, granularity, forceUncompressed, enableVertexSmoothing, weldVerticesBeforeClustering);
        if (spec is null) return false;

        string fullPath = Path.GetFullPath(outputPath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        using var fs = File.Create(fullPath);
        GeneralArenaBuilder.Write(spec, fs, ArenaPlatform.Xbox360, fullPath);
        return true;
    }
}
