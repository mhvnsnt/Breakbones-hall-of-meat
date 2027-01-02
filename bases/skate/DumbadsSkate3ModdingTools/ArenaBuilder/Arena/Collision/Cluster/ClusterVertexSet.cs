using Arena.Collision.Rw;

namespace Arena.Collision.Cluster;

// Sort + dedup vertex set. UnitCluster::SortAndCompressVertexSet (unitcluster.h 86-111). py port 1570-1612.
public static class ClusterVertexSet
{
    public static void SortAndCompress(RwUnitCluster cluster)
    {
        if (cluster.VertexIds.Count == 0) return;
        cluster.VertexIds.Sort();
        int currentIndex = 0;
        int headIndex = 1;
        while (headIndex < cluster.VertexIds.Count)
        {
            if (cluster.VertexIds[headIndex] == cluster.VertexIds[currentIndex])
                headIndex++;
            else
            {
                currentIndex++;
                cluster.VertexIds[currentIndex] = cluster.VertexIds[headIndex];
                headIndex++;
            }
        }
        int newCount = currentIndex + 1;
        if (cluster.VertexIds.Count > newCount)
            cluster.VertexIds.RemoveRange(newCount, cluster.VertexIds.Count - newCount);
    }
}
