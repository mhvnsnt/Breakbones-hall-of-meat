using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// EmbeddedData, RWOBJECTTYPE_EMBEDDEDDATA (0x00EB001B). The DMO gameplay-object aggregate: holds no
// geometry, groups the object's hot points / grind splines / grab splines / visual indicators so the
// runtime can enumerate them together.
//
// Struct (Skate 2 IDA pegasus::tEmbeddedData, 36 B):
// m_TypeID u32 @0x00
// m_iNumHotPoints @0x04, m_iNumGrindSplines @0x08, m_iNumGrabSplines @0x0C, m_iNumVisualIndicators @0x10
// m_pHotPoints @0x14, m_pGrindSplines @0x18, m_pGrabSplines @0x1C, m_pVisualIndicators @0x20 (four table pointers)
//
// Each of the four tables is an array of 8-byte {u32 tag, void* obj} records. In tEmbeddedData::Unfix
// every record's obj pointer is passed through rw::core::arena::UnfixContextImpl::Serialize (converted
// to an arena atom / subreference, NOT a plain intra-object relative offset), then the four base
// pointers are relativized. Emitting a populated table requires the arena composer to allocate atoms
// for the referenced HotPointData / SplineData / GrabData / VisualIndicatorData objects; can't be done
// by this leaf builder alone.
//
// For a DMO that carries its gameplay objects but doesn't need the aggregate enumeration (objects are
// still reachable through the TOC / their own subrefs), the correct value is the empty aggregate: all
// four counts 0 and all four pointers NULL. That's what Build emits today. Populating the tables is
// composer-level work (atom allocation); see EmbeddedData notes in the DMO gap map.
//
public static class EmbeddedDataBuilder
{
    // Empty-but-valid aggregate: 36 bytes, four zero counts and four NULL table pointers.
    public static byte[] Build()
    {
        // m_TypeID(0) + 4 counts(0) + 4 pointers(NULL) = 9 u32 = 36 bytes, all zero.
        return new byte[36];
    }

    private const int HeaderSize = 0x24;   // 36 B: TypeID + 4 counts + 4 table pointers
    private const int RecordSize = 8;      // {u32 tag, u32 atomRef}

    //
    // Build the populated aggregate. Each list holds the arena subref indices of that DMO's hot points /
    // grind splines / grab splines (targets in HotPointData / SplineData / GrabData). Each table record is
    // {tag=0, 0x00800000|subrefIndex}, the atom the runtime resolves back to the element. Layout (verified
    // byte-exact vs stock): header 0x24, then the three tables in order hotpoints, grind splines, grab
    // splines (visual indicators = 0). Matches DmoWiringBuilder's subref ordering.
    //
    public static byte[] Build(
        IReadOnlyList<int> hotpointSubrefs,
        IReadOnlyList<int> grindSplineSubrefs,
        IReadOnlyList<int> grabSplineSubrefs)
    {
        int h = hotpointSubrefs?.Count ?? 0;
        int s = grindSplineSubrefs?.Count ?? 0;
        int g = grabSplineSubrefs?.Count ?? 0;
        if (h == 0 && s == 0 && g == 0) return Build();

        uint hpOff = HeaderSize;
        uint gsOff = hpOff + (uint)(h * RecordSize);
        uint grOff = gsOff + (uint)(s * RecordSize);

        var blob = new List<byte>(HeaderSize + (h + s + g) * RecordSize);
        blob.AddRange(BeU32(0));                 // m_TypeID
        blob.AddRange(BeU32((uint)h));           // m_iNumHotPoints
        blob.AddRange(BeU32((uint)s));           // m_iNumGrindSplines
        blob.AddRange(BeU32((uint)g));           // m_iNumGrabSplines
        blob.AddRange(BeU32(0));                 // m_iNumVisualIndicators
        blob.AddRange(BeU32(h > 0 ? hpOff : 0)); // m_pHotPoints
        blob.AddRange(BeU32(s > 0 ? gsOff : 0)); // m_pGrindSplines
        blob.AddRange(BeU32(g > 0 ? grOff : 0)); // m_pGrabSplines
        blob.AddRange(BeU32(0));                 // m_pVisualIndicators

        foreach (int idx in hotpointSubrefs ?? (IReadOnlyList<int>)Array.Empty<int>()) WriteRecord(blob, 0, Atom(idx));
        foreach (int idx in grindSplineSubrefs ?? (IReadOnlyList<int>)Array.Empty<int>()) WriteRecord(blob, 0, Atom(idx));
        foreach (int idx in grabSplineSubrefs ?? (IReadOnlyList<int>)Array.Empty<int>()) WriteRecord(blob, 0, Atom(idx));

        while ((blob.Count & 0xF) != 0) blob.Add(0); // pad to 16 (stock EmbeddedData is 16-aligned in size)
        return blob.ToArray();
    }

    private static uint Atom(int subrefIndex) => 0x00800000u | (uint)subrefIndex;

    //
    // The tag used in a hot-point / spline / grab / visual-indicator table record's first u32.
    // Exposed for the future composer-driven populated path; not consumed by Build yet.
    //
    internal static void WriteRecord(List<byte> blob, uint tag, uint atomOrRelPtr)
    {
        blob.AddRange(BeU32(tag));
        blob.AddRange(BeU32(atomOrRelPtr));
    }
}
