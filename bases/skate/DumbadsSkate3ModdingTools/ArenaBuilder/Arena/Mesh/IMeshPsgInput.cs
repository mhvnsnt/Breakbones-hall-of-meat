using Arena.Pegasus.Mesh;

namespace Arena.Mesh;

//
// Per-part material info for multi-material mesh PSG. When set, part i uses entry i.
// ChannelConfig: when present, RenderMaterialData is built with only the channels in the JSON (textures + scalars).
//
public sealed record PerPartMaterial(
    string MaterialName,
    RenderMaterialDataBuilder.MaterialTextureOverrides? TextureOverrides,
    string? AttributorMaterialPath,
    RenderMaterialDataBuilder.BlenroseChannelConfig? ChannelConfig = null);

//
// Input for mesh PSG composition. Provides vertices, indices, bounds, and material info.
//
public interface IMeshPsgInput
{
    (float X, float Y, float Z) BoundsMin { get; }
    (float X, float Y, float Z) BoundsMax { get; }
    IReadOnlyList<MeshPart> Parts { get; }
    // Material name for single-material mode (AttribulatorMaterialName channel).
    string MaterialName { get; }
    // Optional. When set, material channels use these GUIDs (single-material mode).
    RenderMaterialDataBuilder.MaterialTextureOverrides? TextureChannelOverrides { get; }
    // AttributorMaterialName stream path (single-material mode). Null = RenderMaterialDataBuilder.DefaultAttributorStream ("environment.default").
    string? AttributorMaterialPath => null;

    // When set (single-material mode), only these channels are built (from BlenRose JSON).
    RenderMaterialDataBuilder.BlenroseChannelConfig? ChannelConfig => null;

    //
    // Optional display name for the instance (e.g. GLB filename stem).
    //
    string? InstanceDisplayName => null;

    //
    // Optional namespace for instance GUID computation (e.g. "mesh_proxy" for proxy builds).
    // When set, used in ComputeInstanceGuid so proxy and main-world meshes get different GUIDs.
    //
    string? InstanceGuidNamespace => null;

    //
    // When non-null, one material per part (multi-material from multiple GLBs). Count must equal Parts.Count.
    // Part i uses PerPartMaterials[i]. When null, single material for all (MaterialName + TextureChannelOverrides).
    //
    IReadOnlyList<PerPartMaterial>? PerPartMaterials => null;
}

//
// One mesh part: vertex bytes, index bytes, material index.
//
public sealed record MeshPart(
    byte[] VertexData,
    byte[] IndexData,
    int MaterialIndex);
