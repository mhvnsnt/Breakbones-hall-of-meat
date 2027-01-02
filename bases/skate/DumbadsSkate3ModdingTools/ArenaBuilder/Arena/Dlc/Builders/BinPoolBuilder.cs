using System.Buffers.Binary;
using System.Text;

namespace Arena.Dlc.Builders;

// Builds a Skate .bin pool file: named chunks, each with a 4-char ASCII magic
// + BE uint32 total-size header, padded to 16 bytes. Only chunk type used is
// the string pool ("StrE") followed by terminator ("EndC"); blob support is
// for callers layering non-string payloads alongside.
//
// AddString writes null-terminated ASCII and returns the absolute file offset
// (8 + index inside the StrE payload, accounting for the chunk header) so
// consumers can store pointers into the pool.
//
// Ported from MinimalDlcBuilder.BinPoolBuilder.
public sealed class BinPoolBuilder
{
    private const int ChunkHeaderSize = 8;
    private const int Alignment = 16;

    private readonly MemoryStream _stringPool = new(1024);

    // Add null-terminated ASCII to the string pool. Returns the absolute file
    // offset where it starts: 8 (chunk header) + index in the StrE payload.
    public uint AddString(string value)
    {
        ArgumentNullException.ThrowIfNull(value);
        uint absOffset = CurrentAbsoluteOffset;
        byte[] bytes = Encoding.ASCII.GetBytes(value);
        _stringPool.Write(bytes, 0, bytes.Length);
        _stringPool.WriteByte(0);
        return absOffset;
    }

    // Append an arbitrary byte blob (no terminator added). Returns the
    // absolute offset of its first byte.
    public uint AddBlob(ReadOnlySpan<byte> bytes)
    {
        uint absOffset = CurrentAbsoluteOffset;
        _stringPool.Write(bytes);
        return absOffset;
    }

    // Append a byte blob, padding its first byte to an alignment-byte boundary.
    // Returns the aligned absolute offset.
    //
    // Required for any blob the engine reads with PowerPC vector loads (lvx),
    // e.g. a cac_body layout whose body_pos/body_rot_axis are VMX Vector3s. lvx
    // ignores the low 4 address bits (loads from addr & ~0xF), so a non-16-aligned
    // layout reads the transform from the wrong address -> garbage matrix -> CAC
    // preview char vanishes. Stock skatercollections.bin keeps every cac_body
    // layout 16-aligned; plain AddBlob (back-to-back, no per-blob align) does not,
    // which vanishes the 2nd+ gesture row.
    //
    // The .bin's dep base is 16-aligned at load and offsets are from file start,
    // so aligning the absolute offset aligns the runtime address.
    public uint AddAlignedBlob(ReadOnlySpan<byte> bytes, int alignment = 16)
    {
        if (alignment <= 0 || (alignment & (alignment - 1)) != 0)
            throw new ArgumentException("Alignment must be a positive power of two.", nameof(alignment));
        uint pad = (uint)((alignment - CurrentAbsoluteOffset % alignment) % alignment);
        for (uint i = 0; i < pad; i++) _stringPool.WriteByte(0);
        uint absOffset = CurrentAbsoluteOffset;
        _stringPool.Write(bytes);
        return absOffset;
    }

    // Serialize to the final .bin: StrE chunk (all string-pool content), then a
    // terminating EndC chunk with an 8-byte zero payload.
    public byte[] BuildBinFile()
    {
        using var output = new MemoryStream();
        WriteChunk(output, "StrE", _stringPool.GetBuffer().AsSpan(0, (int)_stringPool.Length));
        WriteChunk(output, "EndC", new byte[8]);
        return output.ToArray();
    }

    // Absolute file offset of the next byte AddString/AddBlob will write,
    // from the start of the .bin (accounts for the 8-byte StrE header).
    private uint CurrentAbsoluteOffset => (uint)(ChunkHeaderSize + _stringPool.Length);

    private static void WriteChunk(Stream output, string magic, ReadOnlySpan<byte> payload)
    {
        if (Encoding.ASCII.GetByteCount(magic) != 4)
            throw new ArgumentException("Chunk magic must be exactly 4 ASCII characters.", nameof(magic));

        // total size = header (8) + payload + alignment padding
        int unpadded = ChunkHeaderSize + payload.Length;
        int pad = (Alignment - unpadded % Alignment) % Alignment;
        uint total = (uint)(unpadded + pad);

        Span<byte> hdr = stackalloc byte[ChunkHeaderSize];
        Encoding.ASCII.GetBytes(magic, hdr[..4]);
        BinaryPrimitives.WriteUInt32BigEndian(hdr[4..], total);
        output.Write(hdr);
        output.Write(payload);
        if (pad > 0) output.Write(new byte[pad]);
    }
}
