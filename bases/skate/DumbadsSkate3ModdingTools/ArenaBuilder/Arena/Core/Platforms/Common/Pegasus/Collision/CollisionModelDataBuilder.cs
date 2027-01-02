using System.Buffers.Binary;

namespace Arena.Pegasus.Collision;

//
// CollisionModelData object (RW type 0x00EB000A, 20 bytes on disk).
//
// Layout:
// 0x00 m_BoundingVolume  u32, encoded arena dict index of the paired Volume object (inner box volume
// in OTS layouts). Engine resolves to a real pointer via Arena::IdToObject at fixup. Cannot be zero:
// tCollisionModel uses this volume for broad-phase hit-tests against actor capsules; a zero pointer
// crashes cTriggerVolumeManager::TestVolume and the engine silently skips the entire trigger.
// 0x04 m_iNumMeshes  u32, count of mesh table entries.
// 0x08 m_pMeshTable   u32, relative offset (from struct start) to the mesh table when
// m_iNumMeshes != 0xFFFFFFFF; otherwise an encoded single-mesh dict index.
// 0x0C field_0x0C  u32, first (and only, in OTS) mesh table entry.
// 0x10 padding  u32 zero.
//
public static class CollisionModelDataBuilder
{
    // CollisionModelData with m_BoundingVolume = 0 (legacy). Kept for callers that don't yet
    // thread an inner-volume dict index through. Prefer Build(uint) for OTS triggers: the game's
    // cTriggerVolumeManager dereferences the bounding volume during world load and an unset pointer
    // prevents trigger registration.
    public static byte[] Build() => Build(boundingVolumeDictIndex: 0);

    // DMO variant (12 bytes). Verified vs stock DMO barriers: a DMO's tInstance.m_pCModel points
    // here, and Dmo::SimManager::SpawnStatic only spawns when m_iNumMeshes == 0xFFFFFFFF (the DMO
    // sentinel), then reads m_pMeshTable (+0x08) as the dict index of the Assembly whose m_BoneName is the
    // AssemblyDefinition (part count). Stock: {0, 0xFFFFFFFF, 0x17}. The regular 20-byte Build()
    // (m_iNumMeshes=1) is a trigger-volume variant and makes SpawnStatic silently skip the DMO.
    public static byte[] BuildDmo(uint assemblyDictIndex)
    {
        var blob = new byte[12];
        var s = blob.AsSpan();
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0, 4), 0);                  // m_BoundingVolume
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(4, 4), 0xFFFFFFFF);         // m_iNumMeshes = -1 (DMO sentinel)
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(8, 4), assemblyDictIndex);  // m_pMeshTable = Assembly dict index
        return blob;
    }

    // CollisionModelData whose m_BoundingVolume is the encoded arena dict index of the paired
    // inner Volume object. Verified vs retail DW ots_dwmc_01 cSim_Global PSG: trigger i's
    // CollisionModelData (dict idx 4 + i*4) carries m_BoundingVolume = 5 + i*4, the inner box Volume that
    // immediately follows it in the dictionary.
    public static byte[] Build(uint boundingVolumeDictIndex)
    {
        var blob = new byte[20];
        var s = blob.AsSpan();
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(0, 4), boundingVolumeDictIndex);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(4, 4), 1);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(8, 4), 0x0C);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(12, 4), 2);
        BinaryPrimitives.WriteUInt32BigEndian(s.Slice(16, 4), 0);
        return blob;
    }
}

