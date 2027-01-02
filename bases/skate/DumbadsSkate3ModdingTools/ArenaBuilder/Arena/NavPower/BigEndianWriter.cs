using System.Buffers;
using System.Buffers.Binary;

namespace Arena.NavMesh;

//
// Big-endian byte writer for NavPower image assembly. ArrayBufferWriter-backed so the buffer grows
// via pooled arrays and ToMemory exposes bytes without a copy (the old MemoryStream shape did
// ToArray(), duplicating the whole payload; per-tile assembly makes 5+ writers, each up to 100s of KB).
//
internal sealed class BigEndianWriter
{
    private readonly ArrayBufferWriter<byte> _buf;

    public BigEndianWriter() : this(capacity: 1024) { }

    // capacity: Initial buffer size. Callers that know the final size (KD tree,
    // header+payload sums) should pass a tight estimate to avoid pooled-array doubling.
    public BigEndianWriter(int capacity)
    {
        _buf = new ArrayBufferWriter<byte>(Math.Max(16, capacity));
    }

    public long Length => _buf.WrittenCount;

    // Written bytes without copying. Don't write more after taking this view; the buffer is shared.
    public ReadOnlyMemory<byte> ToMemory() => _buf.WrittenMemory;

    public void WriteUInt32(uint v)
    {
        Span<byte> span = _buf.GetSpan(4);
        BinaryPrimitives.WriteUInt32BigEndian(span, v);
        _buf.Advance(4);
    }

    public void WriteInt32(int v) => WriteUInt32(unchecked((uint)v));

    public void WriteFloat32(float v)
    {
        Span<byte> span = _buf.GetSpan(4);
        BinaryPrimitives.WriteSingleBigEndian(span, v);
        _buf.Advance(4);
    }

    public void WriteBytes(ReadOnlySpan<byte> b)
    {
        if (b.IsEmpty) return;
        Span<byte> span = _buf.GetSpan(b.Length);
        b.CopyTo(span);
        _buf.Advance(b.Length);
    }
}
