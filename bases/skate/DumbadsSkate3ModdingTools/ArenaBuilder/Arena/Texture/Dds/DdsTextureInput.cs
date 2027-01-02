namespace Arena.Texture.Dds;

//
// DDS ingest contract for building PS3 texture PSGs.
// Accepted formats: DXT1, DXT5 (and optionally DXT3). Mip chain required for compatibility.
//
public sealed class DdsTextureInput
{
    // Width in pixels (top mip).
    public int Width { get; init; }

    // Height in pixels (top mip).
    public int Height { get; init; }

    // Number of mip levels (at least 1).
    public int MipCount { get; init; }

    // PS3 format byte: 0x86 = DXT1, 0x88 = DXT5, 0x87 = DXT3.
    public byte Ps3Format { get; init; }

    private byte[] _payload = Array.Empty<byte>();

    // Raw texture payload (DDS payload from offset 128: all mips, no DDS header).
    public byte[] Payload
    {
        get => _payload;
        init => _payload = value ?? Array.Empty<byte>();
    }

    // Drops payload bytes once the PSG is written (dedupe registry no longer needs the mips).
    public void ReleasePayloadBytes() => _payload = Array.Empty<byte>();

    //
    // Pitch for the top mip (bytes per row). For DXT1: ((Width+3)/4)*8; for DXT5: ((Width+3)/4)*16.
    // Used in TextureInformationPS3.
    //
    public uint Pitch => Ps3Format == TexturePsgConstants.FormatDxt1 || Ps3Format == TexturePsgConstants.FormatDxt1Alt
        ? (uint)(((Width + 3) / 4) * 8)
        : (uint)(((Width + 3) / 4) * 16);
}
