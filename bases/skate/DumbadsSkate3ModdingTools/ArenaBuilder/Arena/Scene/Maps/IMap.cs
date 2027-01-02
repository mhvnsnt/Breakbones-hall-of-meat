namespace Arena.Scene;

// common shape for every authorable map. Dist (PSF-loaded) and GlbMap
// (GLB-loaded) both implement this so scene tree, inspector pass-throughs,
// picking, and rendering iterate maps without caring about source format.
public interface IMap
{
    Guid Id { get; }
    string Name { get; set; }
    List<TriggerVolume> TriggerVolumes { get; }
    List<Locator> Locators { get; }
    List<Challenge> Challenges { get; }
    List<ImportedMesh> Meshes { get; }
}
