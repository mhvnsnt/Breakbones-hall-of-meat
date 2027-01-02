using Arena.Collision.Math;

namespace Arena.Collision.KdTree;

// Multi-axis split stats. RW KDTreeMultiAxisSplit (rwckdtreebuilder.cpp). py port 813-821.
public sealed class KdTreeMultiAxisSplit
{
    // Split values for all 3 axes. KDTreeMultiAxisSplit::m_value.
    public float[] MValue { get; } = new float[3];
    public int[] MNumLeft { get; } = new int[3];
    public int[] MNumRight { get; } = new int[3];
    public AABBox[] MLeftBBox { get; } = new AABBox[3];
    public AABBox[] MRightBBox { get; } = new AABBox[3];
}
