using System.Buffers.Binary;
using System.Text;

namespace Arena.Pegasus.Collision;

//
// On-disk bytes of pegasus::tTriggerInstanceData (RWOBJECTTYPE_TRIGGERINSTANCEDATA, type id
// 0x00EB0019): the PSG object that registers a set of trigger volumes (boundaries / spot volumes /
// scoring zones) with the engine when a mission's cSim_Global.psf stream loads.
//
// Layout RE'd from sk82_na_f.xex IDA types pegasus::tTriggerInstanceData + pegasus::tTriggerInstance
// (verified vs tTriggerInstanceData::Fixup / Unfix decompile and retail DW DLC OTS PSGs via
// psg_structure_dumper.py).
//
// Header (0x14 bytes):
// 0x00 m_TypeID  u32, class hash (e.g. 0x46DB86E5 in OTS DW PSGs).
// 0x04 m_uiNumInstances  u32, count of tTriggerInstance records.
// 0x08 m_uiNumStrings  u32, count of NUL-terminated names in the string blob.
// 0x0C m_Instances  u32, byte offset (rel struct start) to the first tTriggerInstance. Engine adds
// ptr at fixup. Always 0x20 (16-byte aligned past the 0x14 header).
// 0x10 m_StringList  u32, byte offset (rel struct start) to the string pool. Engine adds ptr at fixup.
//
// Per-instance record (240 bytes, pegasus::tTriggerInstance):
// 0x00 m_TransformMatrix  Matrix44Affine (64 B). Identity for axis-aligned ground volumes.
// 0x40 m_BBox  tAABB (Vec4 m_Min, Vec4 m_Max, w=0 each). World-space AABB.
// 0x60 m_BasePlaneNormal  Vector3 padded to 16 B. (0,1,0,0) for ground-plane volumes (Y-up).
// 0x70 m_BasePlaneLeadingEdge[2]  2x Vector3 padded, corners on the leading (max-X) edge of the
// bottom face: (Xmax,Ymin,Zmax,1), (Xmax,Ymin,Zmin,1).
// 0x90 m_BasePlaneTrailingEdge[2]  2x Vector3 padded, corners on the trailing (min-X) edge of the
// bottom face: (Xmin,Ymin,Zmax,1), (Xmin,Ymin,Zmin,1).
// 0xB0 m_uiGuid  u64, Lookup8 of the volume's identifier string (or any unique 64-bit hash).
// 0xB8 m_uiGuidLocal  u64, engine-side resolution hash (e.g. 0x2c701706003d0bac for
// ots_dwmc_01_challengeboundary).
// 0xC0 m_AttribKey  tAttribPair (u64x2). Both 0xFFFFFFFFFFFFFFFF = "no attrib key" (typical for OTS).
// 0xD0 m_TriggerData  u64, runtime data slot. Always 0 on disk.
// 0xD8 m_TriggerType  u32 enum: 0=Challenge, 1=Stairs, 2=Camera, 3=Crowd.
// 0xDC m_pCModel  u32 encoded dict ID, index of the paired CollisionModelData in the same PSG arena
// dictionary. Engine resolves to a real pointer at fixup.
// 0xE0 m_Name  u32, byte offset (rel struct start) into the string pool.
// 0xE4 m_PadBuffer[12]  always zero on disk.
//
// Bin layout this writer produces:
// [0x00..0x14)  header (m_TypeID, m_uiNumInstances, m_uiNumStrings, m_Instances=0x20, m_StringList=past instances)
// [0x14..0x20)  zero pad to 16-byte align
// [0x20..0x20+N*0xF0)  N x tTriggerInstance records
// [...)         NUL-terminated name strings (one per instance, in m_Name order)
//
public static class TriggerInstanceDataBuilder
{
    // RW object type ID for tTriggerInstanceData (0x00EB0019).
    public const uint TypeIdTriggerInstanceData = 0x00EB0019u;

    // Class hash observed in every retail OTS DLC PSG (DW cSim_Global.psf trigger data).
    public const uint DefaultTypeId = 0x46DB86E5u;

    // Size of one pegasus::tTriggerInstance on disk.
    public const int InstanceStride = 0xF0;

    // Header size before the instance array.
    public const int HeaderSize = 0x14;

    // The instance array always starts 16-byte aligned past the 0x14 header.
    public const int InstancesOffset = 0x20;

    // eTriggerInstanceType enum values from sk82_na_f.xex.
    public enum TriggerType : uint
    {
        Challenge = 0,
        Stairs = 1,
        Camera = 2,
        Crowd = 3,
    }

    //
    // Single trigger volume spec. Polygon footprint lives in the paired CollisionModelData +
    // ClusteredMesh + Volume objects elsewhere in the PSG; this struct is the engine-facing named entry
    // pointing at that data via dictionary index.
    //
    public sealed record InstanceSpec
    {
        // World-space AABB minimum corner. Used for broad-phase culling.
        public required (float X, float Y, float Z) BBoxMin { get; init; }

        // World-space AABB maximum corner.
        public required (float X, float Y, float Z) BBoxMax { get; init; }

        // Stable per-volume identifier hash. Lookup8 of the volume's canonical name
        // (e.g. "ots_dwmc_01_challengeboundary").
        public required ulong Guid { get; init; }

        // Engine-side resolution hash. In retail this is the lookup8 fragment baked into
        // world-painter content (e.g. 0x2c701706003d0bac); for builder-authored content, a stable
        // per-volume hash unique to this DLC.
        public required ulong GuidLocal { get; init; }

        // Display / lookup name written into the string pool. Retail uses the verbose
        // <World>|<volume_basename>|0x<lookup8> path-style string (same string referenced
        // by the per-instance challenge_local_data row's ChallengeBoundary / OTSScoringBoundary attribute
        // in the bin pool).
        public required string Name { get; init; }

        // Dictionary index of the paired pegasus::tCollisionModelData object in the same PSG
        // arena. Engine resolves via Arena::IdToObject during fixup.
        public required uint CollisionModelDictIndex { get; init; }

        // Trigger-volume type. Most challenge volumes use Challenge.
        public TriggerType Type { get; init; } = TriggerType.Challenge;

        // Row-major 4x4 transform matrix (16 floats), written into m_TransformMatrix. Defaults
        // to identity. For rotated volumes (e.g. race gates) set the yaw rotation matrix so the engine
        // orients visual indicators correctly.
        public float[]? TransformMatrix { get; init; }

        // m_BasePlaneLeadingEdge: two world-space corners on the local +X edge of the bottom
        // face: [0]=(+X,Ymin,+Z), [1]=(+X,Ymin,-Z). null falls back to AABB corners (correct for
        // axis-aligned).
        public (float X, float Y, float Z)[]? LeadingEdge { get; init; }

        // m_BasePlaneTrailingEdge: two world-space corners on the local -X edge:
        // [0]=(-X,Ymin,+Z), [1]=(-X,Ymin,-Z). null falls back to AABB corners.
        public (float X, float Y, float Z)[]? TrailingEdge { get; init; }

        // Optional 16-byte attribute key pair. tAttribPair (16 B = 2x u64) defaults to
        // 0xFFFFFFFF, the "no attrib key" sentinel observed in retail OTS volumes.
        public ulong AttribKeyHigh { get; init; } = 0xFFFFFFFFFFFFFFFFul;
        public ulong AttribKeyLow { get; init; } = 0xFFFFFFFFFFFFFFFFul;
    }

    //
    // Build the full pegasus::tTriggerInstanceData payload (0x14 header + N x 240-byte instances +
    // NUL-terminated string pool).
    //
    // instances: Per-volume specs. Order must match the trigger volume reference order in
    // the consumer (e.g. the challenge_local_data row's ChallengeBoundary / OTSScoringBoundary /
    // SpotVolumes attribute names; engine looks volumes up by string match against names written
    // here).
    // typeId: Class hash. Defaults to DefaultTypeId (matches retail OTS PSGs).
    public static byte[] Build(IReadOnlyList<InstanceSpec> instances, uint typeId = DefaultTypeId)
    {
        if (instances == null) throw new ArgumentNullException(nameof(instances));
        if (instances.Count == 0)
            throw new ArgumentException("At least one tTriggerInstance is required.", nameof(instances));

        int instanceArrayBytes = instances.Count * InstanceStride;
        int stringPoolStart = InstancesOffset + instanceArrayBytes;

        // Build string pool first so we know the m_Name offsets per instance.
        var nameBlob = new MemoryStream();
        var nameOffsets = new uint[instances.Count];
        for (int i = 0; i < instances.Count; i++)
        {
            nameOffsets[i] = (uint)(stringPoolStart + nameBlob.Length);
            byte[] ascii = Encoding.ASCII.GetBytes(instances[i].Name);
            nameBlob.Write(ascii, 0, ascii.Length);
            nameBlob.WriteByte(0);
        }

        int totalSize = stringPoolStart + (int)nameBlob.Length;
        var buf = new byte[totalSize];
        var span = buf.AsSpan();

        // Header (0x14 bytes)
        BinaryPrimitives.WriteUInt32BigEndian(span.Slice(0x00, 4), typeId);                         // m_TypeID
        BinaryPrimitives.WriteUInt32BigEndian(span.Slice(0x04, 4), (uint)instances.Count);          // m_uiNumInstances
        BinaryPrimitives.WriteUInt32BigEndian(span.Slice(0x08, 4), (uint)instances.Count);          // m_uiNumStrings (1 string per instance)
        BinaryPrimitives.WriteUInt32BigEndian(span.Slice(0x0C, 4), (uint)InstancesOffset);          // m_Instances (relative offset)
        BinaryPrimitives.WriteUInt32BigEndian(span.Slice(0x10, 4), (uint)stringPoolStart);          // m_StringList (relative offset)
        // 0x14..0x1F is zero-padded by default `new byte[]`  -  no fields here.

        //  Instance records 
        for (int i = 0; i < instances.Count; i++)
        {
            int recOff = InstancesOffset + i * InstanceStride;
            WriteInstance(span.Slice(recOff, InstanceStride), instances[i], nameOffsets[i]);
        }

        //  String pool 
        nameBlob.GetBuffer().AsSpan(0, (int)nameBlob.Length).CopyTo(span.Slice(stringPoolStart));

        return buf;
    }

    private static void WriteInstance(Span<byte> dst, InstanceSpec spec, uint nameOffset)
    {
        // 0x00..0x40  -  m_TransformMatrix (Matrix44Affine).
        // Identity for axis-aligned volumes; yaw rotation for oriented gates.
        if (spec.TransformMatrix is { Length: 16 } tm)
        {
            for (int i = 0; i < 16; i++)
                BinaryPrimitives.WriteSingleBigEndian(dst.Slice(i * 4, 4), tm[i]);
        }
        else
        {
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                    BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x00 + r * 16 + c * 4, 4),
                        r == c ? 1f : 0f);
        }

        // 0x40  -  m_BBox.m_Min (Vec4, w=0)
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x40, 4), spec.BBoxMin.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x44, 4), spec.BBoxMin.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x48, 4), spec.BBoxMin.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x4C, 4), 0f);

        // 0x50  -  m_BBox.m_Max (Vec4, w=0)
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x50, 4), spec.BBoxMax.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x54, 4), spec.BBoxMax.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x58, 4), spec.BBoxMax.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x5C, 4), 0f);

        // 0x60  -  m_BasePlaneNormal (0, 1, 0, w=0). Y-up ground plane.
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x60, 4), 0f);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x64, 4), 1f);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x68, 4), 0f);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x6C, 4), 0f);

        // 0x70  -  m_BasePlaneLeadingEdge[0] (local +X, +Z corner at bottom)
        var le0 = spec.LeadingEdge is { Length: >= 1 } le ? le[0] : (spec.BBoxMax.X, spec.BBoxMin.Y, spec.BBoxMax.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x70, 4), le0.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x74, 4), le0.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x78, 4), le0.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x7C, 4), 1f);

        // 0x80  -  m_BasePlaneLeadingEdge[1] (local +X, −Z corner at bottom)
        var le1 = spec.LeadingEdge is { Length: >= 2 } le2 ? le2[1] : (spec.BBoxMax.X, spec.BBoxMin.Y, spec.BBoxMin.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x80, 4), le1.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x84, 4), le1.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x88, 4), le1.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x8C, 4), 1f);

        // 0x90  -  m_BasePlaneTrailingEdge[0] (local −X, +Z corner at bottom)
        var te0 = spec.TrailingEdge is { Length: >= 1 } te ? te[0] : (spec.BBoxMin.X, spec.BBoxMin.Y, spec.BBoxMax.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x90, 4), te0.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x94, 4), te0.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x98, 4), te0.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0x9C, 4), 1f);

        // 0xA0  -  m_BasePlaneTrailingEdge[1] (local −X, −Z corner at bottom)
        var te1 = spec.TrailingEdge is { Length: >= 2 } te2 ? te2[1] : (spec.BBoxMin.X, spec.BBoxMin.Y, spec.BBoxMin.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0xA0, 4), te1.X);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0xA4, 4), te1.Y);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0xA8, 4), te1.Z);
        BinaryPrimitives.WriteSingleBigEndian(dst.Slice(0xAC, 4), 1f);

        // 0xB0  -  m_uiGuid (BE uint64)
        BinaryPrimitives.WriteUInt64BigEndian(dst.Slice(0xB0, 8), spec.Guid);

        // 0xB8  -  m_uiGuidLocal (BE uint64)
        BinaryPrimitives.WriteUInt64BigEndian(dst.Slice(0xB8, 8), spec.GuidLocal);

        // 0xC0  -  m_AttribKey (tAttribPair = 2 x uint64 BE)
        BinaryPrimitives.WriteUInt64BigEndian(dst.Slice(0xC0, 8), spec.AttribKeyHigh);
        BinaryPrimitives.WriteUInt64BigEndian(dst.Slice(0xC8, 8), spec.AttribKeyLow);

        // 0xD0  -  m_TriggerData (uint64 = 0 on disk; runtime slot)
        BinaryPrimitives.WriteUInt64BigEndian(dst.Slice(0xD0, 8), 0u);

        // 0xD8  -  m_TriggerType (eTriggerInstanceType uint32)
        BinaryPrimitives.WriteUInt32BigEndian(dst.Slice(0xD8, 4), (uint)spec.Type);

        // 0xDC  -  m_pCModel (encoded dict ID  -  engine resolves via Arena::IdToObject)
        BinaryPrimitives.WriteUInt32BigEndian(dst.Slice(0xDC, 4), spec.CollisionModelDictIndex);

        // 0xE0  -  m_Name (relative offset into the string pool, fixed up at load)
        BinaryPrimitives.WriteUInt32BigEndian(dst.Slice(0xE0, 4), nameOffset);

        // 0xE4..0xF0  -  m_PadBuffer[12] = zero (already initialised by `new byte[]`).
    }
}
