using Arena.Collision.KdTree;
using Arena.Collision.Math;

namespace Arena.Collision.Rw;

// KD-tree build graph node. KDTreeBuilder::BuildNode in kdtreebuilder.h
// (m_parent, m_index, m_bbox, m_firstEntry, m_numEntries, m_splitAxis, m_left, m_right).
// Not serialized; KdTreeRuntime.InitializeRuntimeKdTree converts it to runtime branch nodes.
public sealed class RwBuildNode
{
    public RwBuildNode? Parent { get; set; }

    // Depth-first flattened index. int32_t m_index.
    public int MIndex { get; set; }

    public AABBox Bbox { get; set; }

    // First entry in sorted entry slice. uint32_t m_firstEntry.
    public uint MFirstEntry { get; set; }

    // MFirstEntry at node creation. Not in RW; pipeline uses it to detect a rewritten leaf first-entry (clustered mesh).
    public uint MFirstEntryInitial { get; set; }

    // Entry count in this node. uint32_t m_numEntries.
    public uint MNumEntries { get; set; }

    // Split axis when branched. uint32_t m_splitAxis.
    public uint MSplitAxis { get; set; }

    public RwBuildNode? Left { get; set; }
    public RwBuildNode? Right { get; set; }

    public RwBuildNode(RwBuildNode? parent, AABBox bbox, uint firstEntry, uint numEntries)
    {
        Parent = parent;
        MIndex = 0;
        Bbox = bbox;
        MFirstEntry = firstEntry;
        MFirstEntryInitial = firstEntry;
        MNumEntries = numEntries;
        MSplitAxis = 0;
        Left = null;
        Right = null;
    }
}
