using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Collision;

//
// BitTable, RWOBJECTTYPE_BITTABLE (0x0001000F). Physics AssemblyDefinition's self-collision culling
// table: an NxN bit matrix marking which parts may collide with which.
//
// Struct (Skate 2 IDA rw::BitTable, 16 B + bit words):
// m_rows u32 @0x00, m_columns u32 @0x04
// m_arraySize u32 @0x08 (number of u32 words backing the bit grid)
// m_array u32[] @0x0C (the bits; struct declares [1] but real length is m_arraySize)
// A single-part DMO assembly writes {1, 1, 1, 0} (1 row, 1 col, 1 word, no bits set), matches the
// stock dmo_barriers sample.
//
public static class BitTableBuilder
{
    //
    // Empty (all-zero) NxN culling table for a numParts-part assembly: no pair marked (default culling).
    // For numParts=1 this is the stock 16-byte {1,1,1,0}.
    //
    public static byte[] Build(int numParts)
    {
        if (numParts < 1) numParts = 1;
        int bitCount = numParts * numParts;
        int arraySize = (bitCount + 31) / 32;           // u32 words needed to hold N*N bits
        if (arraySize < 1) arraySize = 1;

        var blob = new List<byte>(12 + arraySize * 4);
        blob.AddRange(BeU32((uint)numParts));   // m_rows
        blob.AddRange(BeU32((uint)numParts));   // m_columns
        blob.AddRange(BeU32((uint)arraySize));  // m_arraySize
        for (int i = 0; i < arraySize; i++)
            blob.AddRange(BeU32(0));            // m_array[] (no self-collision pairs set)
        return blob.ToArray();
    }
}
