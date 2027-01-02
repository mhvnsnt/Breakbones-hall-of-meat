using Arena.Collision.Math;

namespace Arena.Collision.Rw;

// Axis-aligned kd split plane. struct KDTreeSplit in rwckdtreebuilder.cpp
// (m_axis, m_value, m_numLeft, m_numRight, child bboxes).
public sealed class RwKdTreeSplit
{
    // Split axis 0=X 1=Y 2=Z. uint32_t m_axis.
    public uint MAxis { get; set; }

    // Split plane position on axis. rwpmath::VecFloat m_value.
    public float MValue { get; set; }

    public uint MNumLeft { get; set; }
    public uint MNumRight { get; set; }
    public AABBox MLeftBBox { get; set; }
    public AABBox MRightBBox { get; set; }

    public RwKdTreeSplit()
    {
        MAxis = 0;
        MValue = 0f;
        MNumLeft = 0;
        MNumRight = 0;
        MLeftBBox = new AABBox(System.Numerics.Vector3.Zero, System.Numerics.Vector3.Zero);
        MRightBBox = new AABBox(System.Numerics.Vector3.Zero, System.Numerics.Vector3.Zero);
    }
}
