using Arena.Collision.Rw;
using Arena.Collision.Serialization;

namespace Arena.Collision.Cluster;

// Rewrite kd-tree leaf nodes with final byte offsets (clusterId + unit offset).
// AdjustKDTreeNodeEntriesForCluster (rwcclusteredmeshbuildermethods.cpp 1877-1946). py port 2058-2160.
public static class KdTreeAdjustForCluster
{
    // Skate triangle unit stream stride.
    private const int UnitSizeBytes = ClusterBinarySerializer.BytesPerTriangleUnit;

    //
    // Rewrite leaf BuildNodes with (clusterId << unitClusterIdShift) + unitByteOffset.
    // RW shift = (unitClusterCount > 65536) ? 20 : 16.
    //
    // assignmentLog: Optional. Appends (unitId, first) per leaf updated, in cluster UnitIds order. Debug only.
    public static int Execute(RwUnitCluster cluster, int clusterId, int unitClusterIdShift, Dictionary<int, RwBuildNode> leafMap, List<(int UnitId, uint First)>? assignmentLog = null)
    {
        int numUnits = cluster.UnitIds.Count;
        int clusterUnitBytes = numUnits * UnitSizeBytes;
        // shift 16 = 16-bit offset (max 65535). overflow corrupts the game lookup.
        if (unitClusterIdShift == 16 && clusterUnitBytes > 65535)
            throw new InvalidOperationException($"Cluster {clusterId} unit stream length {clusterUnitBytes} exceeds 16-bit offset max (65535). Reduce cluster size or use more clusters.");
        if (unitClusterIdShift == 20 && clusterUnitBytes > 0xFFFFF)
            throw new InvalidOperationException($"Cluster {clusterId} unit stream length {clusterUnitBytes} exceeds 20-bit offset max (1048575). Reduce cluster size.");
        uint shiftedClusterId = ((uint)clusterId << unitClusterIdShift);

        // RW AdjustKDTreeNodeEntriesForCluster: run a running sizeofUnitData, rewrite leaf first-entry
        // when the mapped unit id shows up.
        uint sizeofUnitData = 0;
        for (int unitIndex = 0; unitIndex < numUnits; unitIndex++)
        {
            int unitId = cluster.UnitIds[unitIndex];
            if (leafMap.TryGetValue(unitId, out var buildNode))
            {
                if (buildNode.Left != null)
                    throw new InvalidOperationException("BuildNode should be a leaf.");

                uint reformattedStartIndex = shiftedClusterId + sizeofUnitData;
                buildNode.MFirstEntry = reformattedStartIndex;

                if (buildNode.Parent != null)
                {
                    var parent = buildNode.Parent;
                    if (parent.Right == buildNode)
                    {
                        if (parent.Left!.MNumEntries == 0)
                            parent.Left.MFirstEntry = reformattedStartIndex;
                    }
                    else
                    {
                        if (parent.Right!.MNumEntries == 0)
                            parent.Right.MFirstEntry = reformattedStartIndex;
                    }
                }

                assignmentLog?.Add((unitId, reformattedStartIndex));
            }

            // Triangles-only stream: fixed 9-byte unit size.
            sizeofUnitData += UnitSizeBytes;
        }

        return clusterUnitBytes;
    }
}
