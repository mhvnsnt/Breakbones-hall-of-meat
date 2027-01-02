using System;

namespace Arena.Read;

//
// Inverse of ArenaBuilder's XenosTextureTiler. Parses the 24-byte GPUTEXTURE_FETCH_CONSTANT
// the writer emits and un-tiles the Xenos block layout back to a linear BC1/BC2/BC3 mip0, ready for
// a D3D/Vulkan BC texture. Mip0 only  -  that's all the editor preview needs.
//
// Forward layout reference: XenosTextureTiler.GenerateHeader / TileLevel / GetTiledOffset. Every
// step here is the exact inverse of those, same constants.
//
public static class XenosUntiler
{
    public enum BcFormat { Bc1, Bc2, Bc3 }

    public readonly record struct TexDesc(int Width, int Height, BcFormat Format);

    // Decodes the fetch constant (24 bytes) into width/height/format. Returns false on garbage.
    public static bool TryParseFetchConstant(ReadOnlySpan<byte> fc, out TexDesc desc)
    {
        desc = default;
        if (fc.Length < 24) return false;

        // DWORD2 @ +0x08: written plain big-endian (NOT finalized). XenosTextureTiler.GenerateHeader.
        uint dw2 = ReadU32Be(fc, 8);
        int width  = (int)(dw2 & 0x1FFF) + 1;
        int height = (int)((dw2 >> 13) & 0x1FFF) + 1;

        // DWORD1 @ +0x04: finalized (whole-32-bit reverse) then BE. dataFormat = breverse6 of bits [26..31].
        uint dw1 = Reverse32(ReadU32Be(fc, 4));
        uint dataFormatField = (dw1 >> 26) & 0x3F;
        uint dataFormat = BReverse(dataFormatField, 6);

        BcFormat fmt;
        switch (dataFormat)
        {
            case 18: fmt = BcFormat.Bc1; break; // DXT1
            case 19: fmt = BcFormat.Bc2; break; // DXT3
            case 20: fmt = BcFormat.Bc3; break; // DXT5
            default: return false;
        }

        if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
        desc = new TexDesc(width, height, fmt);
        return true;
    }

    // Bytes-per-4x4-block for a BC format. BC1 = 8, BC2/BC3 = 16. (= tiler "pitch")
    public static int Pitch(BcFormat fmt) => fmt == BcFormat.Bc1 ? 8 : 16;

    //
    // Un-tiles tiled (the BaseResource payload) into a linear mip0 BC buffer.
    // Exact inverse of XenosTextureTiler.TileLevel for the unpacked mip0 case.
    //
    public static byte[] UntileMip0(ReadOnlySpan<byte> tiled, TexDesc desc)
    {
        int pitch = Pitch(desc.Format);
        const int blockSize = 4;
        int origBw = Math.Max(1, desc.Width / blockSize);
        int origBh = Math.Max(1, desc.Height / blockSize);
        int tiledBlockWidth = Align(desc.Width, 128) / blockSize;
        int logBpb = Log2(pitch);

        var linear = new byte[origBw * origBh * pitch];

        for (int dy = 0; dy < origBh; dy++)
        {
            for (int dx = 0; dx < origBw; dx++)
            {
                int swz = GetTiledOffset(dx, dy, tiledBlockWidth, logBpb);
                int tiledIdx = swz * pitch;
                int linIdx = (dy * origBw + dx) * pitch;
                if (tiledIdx + pitch > tiled.Length || linIdx + pitch > linear.Length) continue;
                // Undo endian mode 1: swap each 16-bit pair back. (symmetric with the forward swap)
                for (int i = 0; i < pitch; i += 2)
                {
                    linear[linIdx + i]     = tiled[tiledIdx + i + 1];
                    linear[linIdx + i + 1] = tiled[tiledIdx + i];
                }
            }
        }
        return linear;
    }

    // --- exact ports of the tiler's helpers -----------------------------------

    // XenosTextureTiler.GetTiledOffset (dds_to_x360.py get_xbox360_tiled_offset).
    private static int GetTiledOffset(int x, int y, int width, int logBpb)
    {
        int alignedWidth = Align(width, 32);
        int macro = ((x >> 5) + (y >> 5) * (alignedWidth >> 5)) << (logBpb + 7);
        int micro = ((x & 7) + ((y & 0xE) << 2)) << logBpb;
        int offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
        int address =
            ((offset & ~0x1FF) << 3) +
            ((y & 16) << 7) +
            ((offset & 0x1C0) << 2) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
            (offset & 0x3F);
        return address >> logBpb;
    }

    private static uint BReverse(uint val, int size)
    {
        uint r = 0;
        for (int i = 0; i < size; i++) { r = (r << 1) | (val & 1u); val >>= 1; }
        return r;
    }

    private static uint Reverse32(uint v)
    {
        uint r = 0;
        for (int i = 0; i < 32; i++) { r = (r << 1) | (v & 1u); v >>= 1; }
        return r;
    }

    private static int Align(int v, int a) => (v + a - 1) & ~(a - 1);

    private static int Log2(int n)
    {
        int r = -1;
        while (n > 0) { r++; n >>= 1; }
        return r;
    }

    private static uint ReadU32Be(ReadOnlySpan<byte> b, int o)
        => (uint)((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]);
}
