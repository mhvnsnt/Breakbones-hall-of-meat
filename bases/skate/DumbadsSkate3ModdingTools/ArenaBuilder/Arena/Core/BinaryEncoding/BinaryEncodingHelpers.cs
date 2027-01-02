using System.Buffers;
using System.Buffers.Binary;

namespace Arena.BinaryEncoding;

//
// Big-endian PSG encoding helpers.
//
// The legacy BeU32/BeU16/BeU64/BeF32 methods return fresh byte[] and are almost always followed by
// list.AddRange(BeU32(x)), which boxes the array as IEnumerable. Kept for legacy callers; new code should
// use the WriteBeU* extension methods on IBufferWriter below, which write directly into a pooled span with
// zero per-call allocation and no enumerator boxing.
//
public static class BinaryEncodingHelpers
{
    // uint32 to big-endian bytes. Legacy: allocates a 4-byte array; prefer WriteBeU32.
    public static byte[] BeU32(uint value)
    {
        var bytes = new byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(bytes, value);
        return bytes;
    }

    // uint16 to big-endian bytes. Legacy: allocates a 2-byte array; prefer WriteBeU16.
    public static byte[] BeU16(ushort value)
    {
        var bytes = new byte[2];
        BinaryPrimitives.WriteUInt16BigEndian(bytes, value);
        return bytes;
    }

    // uint64 to big-endian bytes. Legacy: allocates an 8-byte array; prefer WriteBeU64.
    public static byte[] BeU64(ulong value)
    {
        var bytes = new byte[8];
        BinaryPrimitives.WriteUInt64BigEndian(bytes, value);
        return bytes;
    }

    // float32 to big-endian bytes. Legacy: allocates a 4-byte array; prefer WriteBeF32.
    public static byte[] BeF32(float value)
    {
        var bytes = new byte[4];
        BinaryPrimitives.WriteSingleBigEndian(bytes, value);
        return bytes;
    }

    // Allocation-free fast path. Each call grabs a span from the writer (which must already have
    // pre-allocated capacity), writes in-place, and advances. No byte[], no AddRange, no enumerator boxing,
    // which is what the legacy BeU* callers paid per field. PSG builders write tens to hundreds of fields
    // per mesh part / texture / material, times thousands of PSGs per tile build: highest-leverage
    // allocation cleanup in the writer hot path.
    public static void WriteBeU32(this IBufferWriter<byte> w, uint value)
    {
        Span<byte> span = w.GetSpan(4);
        BinaryPrimitives.WriteUInt32BigEndian(span, value);
        w.Advance(4);
    }

    public static void WriteBeU16(this IBufferWriter<byte> w, ushort value)
    {
        Span<byte> span = w.GetSpan(2);
        BinaryPrimitives.WriteUInt16BigEndian(span, value);
        w.Advance(2);
    }

    public static void WriteBeU64(this IBufferWriter<byte> w, ulong value)
    {
        Span<byte> span = w.GetSpan(8);
        BinaryPrimitives.WriteUInt64BigEndian(span, value);
        w.Advance(8);
    }

    public static void WriteBeF32(this IBufferWriter<byte> w, float value)
    {
        Span<byte> span = w.GetSpan(4);
        BinaryPrimitives.WriteSingleBigEndian(span, value);
        w.Advance(4);
    }

    // Append raw bytes (e.g. payload, sub-blob) to the writer.
    public static void WriteBytes(this IBufferWriter<byte> w, ReadOnlySpan<byte> bytes)
    {
        if (bytes.Length == 0) return;
        Span<byte> span = w.GetSpan(bytes.Length);
        bytes.CopyTo(span);
        w.Advance(bytes.Length);
    }

    // Append count zero bytes (header padding / alignment fill; replaces byte-by-byte
    // list.Add(0) loops in GenericArenaWriter with a single span clear).
    public static void WriteZeros(this IBufferWriter<byte> w, int count)
    {
        if (count <= 0) return;
        Span<byte> span = w.GetSpan(count);
        span.Slice(0, count).Clear();
        w.Advance(count);
    }
}
