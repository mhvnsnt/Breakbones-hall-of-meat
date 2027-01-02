namespace Arena.Collision.KdTree;

// KD-tree build constants. RW: rwckdtreebuilder.cpp 24-33; clusteredmeshbuilder.h Parameters (split threshold line 180);
// kdtreebuilder.h (large-item 42, min similar 50, min child proportion 58, max entries 66 = rwcKDTREEBUILER_DEFAULTMAXENTRIESPERNODE);
// kdtreebase.h rwcKDTREE_MAX_DEPTH line 40. py port 646-652, 705-707.
public static class KdTreeConstants
{
    // Don't split if node has this many or fewer entries. RW default: clusteredmeshbuilder.h line 180.
    public const int KdtreeSplitThreshold = 8;

    //
    // Max entries per node before the non-spatial safety-net split fires.
    // RW default (rwcKDTREEBUILER_DEFAULTMAXENTRIESPERNODE, kdtreebuilder.h line 66) is 63.
    // Lowered to 48: keeps leaves near stock size (runtime queries stay near stock cost) but trips the safety net
    // sooner, keeping the densest DLC leaves under the 255-vert cluster cap at depth RwcKdtreeMaxDepth.
    //
    public const int KdtreeMaxEntriesPerNode = 48;
    //
    // SAH split cost cutoff. RW default (rwcKDTREEBUILD_SPLIT_COST_THRESHOLD, rwckdtreebuilder.cpp line 28) is 0.95,
    // very lax: accepts near-no-gain splits (1/N) that burn a depth level for almost no entry reduction. Most
    // important knob: SAH gets first dibs in KdTreeSah, so a bad accepted split stops the safety net firing on that
    // subtree. Tightened to 0.625: keeps most stock-shaped splits, rejects clearly bad ones so the safety net
    // (MinChildEntriesThreshold=0.35) has the depth budget to fit dense leaves under the 255-vert cap.
    // 0.8 was tested and still hit depth 33 on DIST_Fireside Dome dense leaves (empirical upper bound).
    //
    public const float RwcKdtreebuildSplitCostThreshold = 0.625f;

    // rwckdtreebuilder.cpp line 33; rwcKDTREEBUILD_EMPTY_LEAF_THRESHOLD.
    public const float RwcKdtreebuildEmptyLeafThreshold = 0.6f;

    // RW default: kdtreebuilder.h line 42; rwcKDTREEBUILDER_DEFAULTLARGEITEMTHRESHOLD.
    public const float KdtreeDefaultLargeItemThreshold = 0.8f;

    //
    // Min fraction of entries each side of a non-spatial safety-net split must hold.
    // RW default (rwcKDTREEBUILDER_DEFAULTMINPROPORTIONNODEENTRIES, kdtreebuilder.h line 58) is 0.3 (30/70 allowed).
    // Raised to 0.35: slightly tighter than stock so the safety net shrinks the heavy child a bit faster
    // (x0.65 vs x0.70 per level) on degenerate dense leaves.
    //
    public const float KdtreeMinChildEntriesThreshold = 0.35f;

    // RW default: kdtreebuilder.h line 50; rwcKDTREEBUILDER_DEFAULTMINSIMILARSIZETHRESHOLD.
    public const float KdtreeMinSimilarAreaThreshold = 0.8f;
    // RW 6.14.00: kdtreebase.h line 40.
    public const int RwcKdtreeMaxDepth = 32;
}
