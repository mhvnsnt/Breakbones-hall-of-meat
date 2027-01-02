namespace Arena.Collision.Rw;

// rw::collision::ClusteredMeshCluster::Vertex32: 16-bit vertex compression origin (int32 x,y,z in RW).
// meshbuilder/detail/unitcluster.h clusterOffset.
public readonly record struct RwVertex32(int X, int Y, int Z)
{
    public static implicit operator RwVertex32((int X, int Y, int Z) t) => new(t.X, t.Y, t.Z);
}
