using System.Numerics;
using Arena.Pegasus.Collision;
using Arena.Format;

namespace Arena.Collision;

//
// Builds a world/sim collision arena that statically places one or more DMOs. Ground collision comes from
// an ICollisionInput (e.g. DmoPrimitives.GroundPlane); the placement census is a DMOData object listing,
// per placed DMO, a transform + the DMO model's asset GUID. At world load, Dmo::SimManager::SpawnStatic
// walks this census, resolves each m_uiGuidInstance against the registered DMO models, and spawns the
// physics + visual bodies.
//
// Run order: build the DMO model rx2 first (it yields the asset GUID), then pass that GUID here as a
// Placement. No vault rows involved; static placement is pure arena content.
//
public static class WorldSimDmoComposer
{
    // One placed DMO: which model (by asset GUID) and where (transform + world-space AABB).
    public readonly record struct Placement(
        ulong AssetGuid,
        Matrix4x4 Transform,
        Vector3 BBoxMin,
        Vector3 BBoxMax,
        string Name,
        ulong? LocalGuid = null,
        ulong? GlobalGuid = null);

    //
    // Compose the world sim spec: ground collision + a DMOData census built from placements.
    // null if the ground has no geometry (same contract as CollisionPsgComposer.Compose).
    //
    public static ArenaSpec? Compose(
        ICollisionInput ground,
        IReadOnlyList<Placement> placements,
        float granularity = 0f,
        bool forceUncompressed = false,
        bool enableVertexSmoothing = true)
    {
        ArgumentNullException.ThrowIfNull(placements);

        var census = new List<DataModelObjectBuilder.DmoModelEntry>(placements.Count);
        foreach (var p in placements)
        {
            census.Add(new DataModelObjectBuilder.DmoModelEntry(
                Transform: p.Transform,
                BBoxMin: p.BBoxMin,
                BBoxMax: p.BBoxMax,
                Guid: p.GlobalGuid ?? p.AssetGuid,
                GuidLocal: p.LocalGuid ?? p.AssetGuid,
                GuidInstance: p.AssetGuid,     // = m_uiGuidInstance, the field SpawnStatic looks up
                Name: p.Name));
        }

        return CollisionPsgComposer.Compose(
            ground, granularity, forceUncompressed, enableVertexSmoothing,
            weldVerticesBeforeClustering: true,
            dmoCensus: census);
    }
}
