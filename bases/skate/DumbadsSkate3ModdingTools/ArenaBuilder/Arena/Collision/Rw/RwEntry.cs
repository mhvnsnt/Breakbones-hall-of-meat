namespace Arena.Collision.Rw;

// KD-tree entry. struct Entry in rwckdtreebuilder.cpp (uint32_t entryIndex, float entryBBoxSurfaceArea).
public sealed class RwEntry
{
    // Original triangle index. entryIndex.
    public uint EntryIndex { get; set; }

    // Bbox surface area. entryBBoxSurfaceArea.
    public float EntryBBoxSurfaceArea { get; set; }

    public RwEntry(uint entryIndex, float bboxSurfaceArea)
    {
        EntryIndex = entryIndex;
        EntryBBoxSurfaceArea = bboxSurfaceArea;
    }
}
