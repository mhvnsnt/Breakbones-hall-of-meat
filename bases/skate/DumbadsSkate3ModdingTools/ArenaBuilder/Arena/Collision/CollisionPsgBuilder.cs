using Arena.Format;

using Arena.Pegasus.Collision;

namespace Arena.Collision;

// Top-level PSG build. Composes via CollisionPsgComposer, writes via GenericArenaWriter.
public sealed class CollisionPsgBuilder
{
    public bool ForceUncompressed { get; set; } = true;
    public bool EnableVertexSmoothing { get; set; } = true;

    //
    // Weld by position before clustered mesh build. Tile pipeline sets false when collision was already welded after chunk merge.
    //
    public bool WeldVerticesBeforeClustering { get; set; } = true;

    public float Granularity { get; set; } = 0.001f;

    //
    // Optional static-DMO placement census to embed as a DMOData object in this collision arena.
    // Used by the tile pipeline to place DMOs in the cSim tile that contains them (the engine reads
    // DMOData from the streamed tile's sim arena). Null/empty = no DMOData object.
    //
    public IReadOnlyList<DataModelObjectBuilder.DmoModelEntry>? DmoCensus { get; set; }

    //
    // Build full PSG into stream. true if a PSG was written, false when input has no mesh geometry
    // (spline-only / empty). false writes no bytes, so the caller can skip/delete the output path with no
    // zero-byte corrupt PSG left behind. Never throws on empty input, which is what lets tile batch exports
    // keep going.
    //
    public bool Build(ICollisionInput input, Stream output, ArenaPlatform platform = ArenaPlatform.Ps3)
    {
        ArenaSpec? spec = CollisionPsgComposer.Compose(
            input,
            Granularity,
            ForceUncompressed,
            EnableVertexSmoothing,
            WeldVerticesBeforeClustering,
            DmoCensus);
        if (spec == null)
            return false;
        GeneralArenaBuilder.Write(spec, output, platform);
        return true;
    }
}

// Optional: provide per-face surface IDs for cluster serialization.
public interface ICollisionInputWithSurfaceIds : ICollisionInput
{
    IReadOnlyList<int>? SurfaceIds { get; }
}
