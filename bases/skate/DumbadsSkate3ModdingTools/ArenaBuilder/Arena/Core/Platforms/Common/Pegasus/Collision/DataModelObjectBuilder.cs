using System.Numerics;
using System.Text;
using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// DmoData, RWOBJECTTYPE_DMODATA (0x00EB001D). The DMO's self-descriptor: one tDMO row per model
// instance carried by this rx2 (a standalone DMO model rx2 has exactly one).
//
// Struct (Skate 2 IDA pegasus::tDMOData, 20 B):
// m_TypeID u32 @0x00 (0 on disk), m_uiNumDMOs @0x04, m_uiNumStrings @0x08
// m_DMOs ptr @0x0C -> tDMO array, m_StringList ptr @0x10 -> string pool
// Element (pegasus::tDMO, 128 B): m_TransformMatrix Matrix44Affine @0x00 (64 B), m_BBox tAABB @0x40
// (32 B), m_uiGuid u64 @0x60 (global model GUID), m_uiGuidLocal u64 @0x68 (sim-model id, read at
// obj+104 by GetSimModelIDFromInstanceID), m_uiGuidInstance u64 @0x70 (= the rx2 filename / AssetID
// GUID), m_Instance ptr @0x78, m_Name ptr @0x7C.
//
// Serialization (tDMOData::Unfix/Fixup, Refix is a thunk to Fixup): Unfix relativizes m_DMOs,
// m_StringList, and per tDMO m_Instance+m_Name. Fixup rebases m_DMOs/m_StringList/m_Name but zeroes
// m_Instance: the runtime re-resolves the mesh instance from m_uiGuidInstance via the sim asset
// registry. So m_Instance is load-nulled regardless of its on-disk value; we write 0.
//
// All pointer fields written as relative byte offsets within the object (0 = NULL).
//
public static class DataModelObjectBuilder
{
    // One model row. Transform is row-major (identity for a model rx2).
    public readonly record struct DmoModelEntry(
        Matrix4x4 Transform,
        Vector3 BBoxMin,
        Vector3 BBoxMax,
        ulong Guid,
        ulong GuidLocal,
        ulong GuidInstance,
        string Name);

    private const int HeaderSize = 0x14;     // 20 B tDMOData fields
    private const int ArrayAlign = 0x20;     // tDMO array is 16-aligned; stock pads header 0x14 to 0x20
    private const int DmoSize = 128;         // sizeof(tDMO)

    //
    // Empty tDMOData (20 zero bytes): no DMO rows, no strings. Kept for the collision-only PSG path,
    // which does not register any static DMO census from this chunk.
    //
    public static byte[] Build() => new byte[20];

    // Build a real tDMOData from one or more model rows (a model rx2 passes exactly one).
    public static byte[] Build(IReadOnlyList<DmoModelEntry> entries)
    {
        if (entries == null || entries.Count == 0)
            return Build();

        int n = entries.Count;
        uint dmosOff = ArrayAlign;                              // tDMO array after padded header
        uint stringsOff = dmosOff + (uint)(n * DmoSize);        // string pool after the array

        // Name pool: each row's name, ASCII + NUL. Record each name's offset within the object.
        var pool = new List<byte>();
        var nameOffsets = new uint[n];
        for (int i = 0; i < n; i++)
        {
            nameOffsets[i] = stringsOff + (uint)pool.Count;
            pool.AddRange(Encoding.ASCII.GetBytes(entries[i].Name ?? string.Empty));
            pool.Add(0);
        }

        var blob = new List<byte>((int)stringsOff + pool.Count);

        // Header (tDMOData, 20 B) + pad to 0x20.
        blob.AddRange(BeU32(0));                 // m_TypeID (0 on disk)
        blob.AddRange(BeU32((uint)n));           // m_uiNumDMOs
        blob.AddRange(BeU32((uint)n));           // m_uiNumStrings (one name per row)
        blob.AddRange(BeU32(dmosOff));           // m_DMOs
        blob.AddRange(BeU32(stringsOff));        // m_StringList -> pool base
        while (blob.Count < ArrayAlign) blob.Add(0);

        // tDMO array (128 B each).
        for (int i = 0; i < n; i++)
        {
            var e = entries[i];
            HotPointDataBuilder.WriteMatrix44(blob, e.Transform);   // +0x00 (64)
            HotPointDataBuilder.WriteAabb(blob, e.BBoxMin, e.BBoxMax); // +0x40 (32)
            blob.AddRange(BeU64(e.Guid));                           // +0x60 m_uiGuid
            blob.AddRange(BeU64(e.GuidLocal));                      // +0x68 m_uiGuidLocal
            blob.AddRange(BeU64(e.GuidInstance));                   // +0x70 m_uiGuidInstance (= AssetID)
            blob.AddRange(BeU32(0));                                // +0x78 m_Instance (load-zeroed by Fixup)
            blob.AddRange(BeU32(nameOffsets[i]));                   // +0x7C m_Name -> pool
        }

        blob.AddRange(pool);
        return blob.ToArray();
    }
}
