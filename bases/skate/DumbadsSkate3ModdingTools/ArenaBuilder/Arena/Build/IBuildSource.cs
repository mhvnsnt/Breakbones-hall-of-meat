using System.Collections.Generic;
using System.Threading;
using Arena.Glb;
using Arena.Texture;

namespace Arena.Build;

//
// Abstraction over "a thing that produces flattened mesh data + resolved texture
// sources for a single logical mesh source." TileBuildPipeline operates on a
// list of these (currently only GlbBuildSource) so the
// tile-splitting / texture-emission / PSG-writing core stays decoupled from the
// input form and a future non-GLB source could implement it without touching
// the pipeline.
//
public interface IBuildSource
{
    //
    // Stable identifier used as the lookup key in per-source dictionaries
    // (e.g. meshByTile.Parts stores this string; textureBuildByTileGlb
    // is keyed by (tile, sourceKey)). For GLB sources this is the absolute GLB
    // path; any future source must supply something deterministic so GUIDs
    // remain stable across builds.
    //
    string SourceKey { get; }

    //
    // Human-readable short name; analogous to Path.GetFileNameWithoutExtension(glbPath).
    // Used as the default dominant-material name fallback and in some log lines.
    //
    string SourceStem { get; }

    //
    // Phase 1: produce already-flattened, world-space mesh primitives.
    // For GLB sources this is ModelRoot.Load + MeshVertexFlattener.FlattenAllWithOverflowSplits.
    // For direct sources callers supply the data as constructed Results.
    //
    IReadOnlyList<MeshVertexFlattener.Result> LoadMeshes(CancellationToken cancellationToken);

    //
    // Phase 2A: produce the texture sources for one of the materials this source
    // contributes to. Called once per source by the parallel texture-emission
    // loop. materialName is the dominant material picked by
    // GlbUtilities.PickDominantMaterial; guidNamespace
    // is the stable namespace string fed to GUID derivation so the same source
    // produces the same GUIDs across builds.
    //
    GlbTextureAutoBuilder.ResolvedGlbTextureSources ResolveTextures(
        string materialName,
        string guidNamespace,
        CancellationToken cancellationToken);
}
