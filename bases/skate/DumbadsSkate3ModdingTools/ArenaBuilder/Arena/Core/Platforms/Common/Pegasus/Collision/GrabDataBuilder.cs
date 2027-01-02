using System.Numerics;
using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// GrabData, RWOBJECTTYPE_GRABDATA (0x00EB001F). Grabbable / vaultable volumes on a DMO.
//
// Struct (Skate 2 IDA pegasus::tGrabData, 32 B):
// m_uiNumGrabs u32 @0x00, m_uiNumSplinePoints @0x04, m_uiNumApproachPoints @0x08,
// m_uiNumApproachVectors @0x0C
// m_pGrabs @0x10, m_pSPArray @0x14, m_pAPArray @0x18, m_pAVArray @0x1C (all pointers)
// Element (pegasus::tGrab, 80 B): m_BBox tAABB @0x00 (32 B), m_AttribulatorKey tAttribPair @0x20
// (ClassKey u64 + InstanceKey u64, the vault link), m_pSplinePoints @0x30, m_pApproachPoints @0x34,
// m_pApproachVectors @0x38, m_Flags u32 @0x3C, m_Type u32 @0x40, then u8 counts nSP/nAP/nAV/pad @0x44..0x47.
//
// tGrabData::Unfix relativizes the 4 array base pointers and, per grab, the 3 point-array pointers.
// Point arrays are rw::math::vpu::Vector4 (16 B each). Everything written as relative byte offsets
// within the object (0 = NULL); the runtime fixup rebases them.
//
public static class GrabDataBuilder
{
    // One grab volume. Point lists are stored in shared pooled arrays; per-grab pointers
    // index into each grab's slice of that pool.
    public readonly record struct Grab(
        Vector3 BBoxMin,
        Vector3 BBoxMax,
        ulong AttribClassKey,
        ulong AttribInstanceKey,
        IReadOnlyList<Vector4> SplinePoints,
        IReadOnlyList<Vector4> ApproachPoints,
        IReadOnlyList<Vector4> ApproachVectors,
        uint Flags,
        uint Type);

    private const int HeaderSize = 0x20;   // 32 B, already 16-aligned
    private const int GrabSize = 80;       // sizeof(tGrab)

    // Minimal valid object: no grabs. 32 bytes (all counts 0, all pointers NULL).
    public static byte[] BuildEmpty() => new byte[32];

    public static byte[] Build(IReadOnlyList<Grab>? grabs)
    {
        if (grabs == null || grabs.Count == 0)
            return BuildEmpty();

        int numGrabs = grabs.Count;
        int numSP = 0, numAP = 0, numAV = 0;
        foreach (var g in grabs)
        {
            numSP += g.SplinePoints?.Count ?? 0;
            numAP += g.ApproachPoints?.Count ?? 0;
            numAV += g.ApproachVectors?.Count ?? 0;
        }

        // Layout: [header 0x20][grabs N*80][SP array][AP array][AV array]. Each Vector4 is 16 B, tGrab
        // is 80 B, header is 32 B, all multiples of 16, so 16-alignment is preserved throughout.
        uint grabsOff = HeaderSize;
        uint spOff = grabsOff + (uint)(numGrabs * GrabSize);
        uint apOff = spOff + (uint)(numSP * 16);
        uint avOff = apOff + (uint)(numAP * 16);

        var blob = new List<byte>((int)avOff + numAV * 16);

        // Header (tGrabData, 32 B)
        blob.AddRange(BeU32((uint)numGrabs));
        blob.AddRange(BeU32((uint)numSP));
        blob.AddRange(BeU32((uint)numAP));
        blob.AddRange(BeU32((uint)numAV));
        blob.AddRange(BeU32(numGrabs > 0 ? grabsOff : 0));
        blob.AddRange(BeU32(numSP > 0 ? spOff : 0));
        blob.AddRange(BeU32(numAP > 0 ? apOff : 0));
        blob.AddRange(BeU32(numAV > 0 ? avOff : 0));

        // Grab elements (80 B each). Track running offsets into each pooled point array.
        uint spCursor = spOff, apCursor = apOff, avCursor = avOff;
        foreach (var g in grabs)
        {
            int nSP = g.SplinePoints?.Count ?? 0;
            int nAP = g.ApproachPoints?.Count ?? 0;
            int nAV = g.ApproachVectors?.Count ?? 0;

            HotPointDataBuilder.WriteAabb(blob, g.BBoxMin, g.BBoxMax); // +0x00 (32)
            blob.AddRange(BeU64(g.AttribClassKey));                    // +0x20 m_AttribulatorKey.ClassKey
            blob.AddRange(BeU64(g.AttribInstanceKey));                 // +0x28 .InstanceKey
            blob.AddRange(BeU32(nSP > 0 ? spCursor : 0));              // +0x30 m_pSplinePoints
            blob.AddRange(BeU32(nAP > 0 ? apCursor : 0));              // +0x34 m_pApproachPoints
            blob.AddRange(BeU32(nAV > 0 ? avCursor : 0));              // +0x38 m_pApproachVectors
            blob.AddRange(BeU32(g.Flags));                            // +0x3C m_Flags
            blob.AddRange(BeU32(g.Type));                             // +0x40 m_Type
            blob.Add((byte)nSP);                                      // +0x44 m_iNumSplinePoints
            blob.Add((byte)nAP);                                      // +0x45 m_iNumApproachPoints
            blob.Add((byte)nAV);                                      // +0x46 m_iNumApproachVectors
            blob.Add(0);                                              // +0x47 m_iPad
            // tGrab is GrabSize (0x50); the fields above only reach +0x48. Pad the trailing bytes so each
            // element is exactly GrabSize. Header/pointer offsets (spOff etc.) are computed as
            // numGrabs*GrabSize, so writing a short (0x48) element makes every grab after grab0 drift and
            // dumps spline-point coords into the next grab's pointer slots; the arena fixup then relocates
            // a coord (+base) into a bogus pointer, AV when the grab query dereferences it.
            // (Stock dmo_boxes: grab element is 0x50 with +0x48..0x4F = 0.)
            const int GrabFieldEnd = 0x48;
            blob.AddRange(new byte[GrabSize - GrabFieldEnd]);         // +0x48..0x4F pad to 0x50

            spCursor += (uint)(nSP * 16);
            apCursor += (uint)(nAP * 16);
            avCursor += (uint)(nAV * 16);
        }

        // Pooled point arrays (Vector4, 16 B each), in the same grab order.
        foreach (var g in grabs) WriteVec4Array(blob, g.SplinePoints);
        foreach (var g in grabs) WriteVec4Array(blob, g.ApproachPoints);
        foreach (var g in grabs) WriteVec4Array(blob, g.ApproachVectors);

        return blob.ToArray();
    }

    private static void WriteVec4Array(List<byte> blob, IReadOnlyList<Vector4>? pts)
    {
        if (pts == null) return;
        foreach (var p in pts)
        {
            blob.AddRange(BeF32(p.X));
            blob.AddRange(BeF32(p.Y));
            blob.AddRange(BeF32(p.Z));
            blob.AddRange(BeF32(p.W));
        }
    }
}
