using BCnEncoder.Decoder;
using BCnEncoder.Shared;

namespace Arena.Read;

//
// CPU-side counterpart to PsgTextureGpuLoader: decodes a texture PSG's
// BC1/2/3 mip-0 to raw RGBA8 bytes (no GPU dependency), for hosts that build their own
// image (e.g. the WPF editor turning it into a BitmapSource). Mirrors the GPU loader's
// PSG parse exactly so PS3 (.psf) and Xbox-360 (.xsf, Xenos-tiled) both decode.
//
public static class PsgTextureCpuLoader
{
    public readonly record struct CpuTexture(int Width, int Height, byte[] Rgba);

    public static bool TryDecode(byte[] psgBytes, int? preferredTextureDictIndex, out CpuTexture tex)
    {
        tex = default;
        if (psgBytes.Length < 12 || !PsgReader.LooksLikePsg(psgBytes)) return false;

        PsgReader psg;
        try { psg = new PsgReader(psgBytes); psg.Parse(); }
        catch { return false; }

        PsgReader.DictEntry? texStruct = null;
        PsgReader.DictEntry? brEntry = null;

        if (preferredTextureDictIndex is int idx &&
            idx >= 0 && idx < psg.DictEntries.Count &&
            psg.DictEntries[idx].TypeId == PsgReader.TypeIds.Texture)
        {
            texStruct = psg.DictEntries[idx];
        }
        foreach (var e in psg.DictEntries)
        {
            if (e.TypeId == PsgReader.TypeIds.Texture && texStruct is null) texStruct = e;
            if (e.IsBaseResource && brEntry is null) brEntry = e;
        }
        if (texStruct is null || brEntry is null) return false;

        long texOff = texStruct.IsBaseResource ? psg.MainBase + texStruct.Ptr : texStruct.Ptr;
        if (texOff + 12 > psg.Data.Length) return false;

        if (psg.IsXbox360)
            return TryDecodeXbox(psg, texStruct, brEntry, texOff, out tex);

        byte ps3Fmt = psg.Data[(int)texOff];
        int width = psg.U16Be((int)texOff + 8);
        int height = psg.U16Be((int)texOff + 10);
        if (width == 0 || height == 0) return false;

        long payloadOff = psg.MainBase + brEntry.Ptr;
        uint payloadLen = brEntry.Size;
        if (payloadOff + payloadLen > psg.Data.Length) return false;

        CompressionFormat fmt = ps3Fmt switch
        {
            0x86 => CompressionFormat.Bc1,
            0x87 => CompressionFormat.Bc2,
            0x88 => CompressionFormat.Bc3,
            _ => CompressionFormat.Bc3,
        };
        int blockBytes = fmt == CompressionFormat.Bc1 ? 8 : 16;
        int mip0Bytes = Math.Max(1, (width + 3) / 4) * Math.Max(1, (height + 3) / 4) * blockBytes;
        var bc = new byte[mip0Bytes]; // zero-padded if the on-disk payload is short
        int copyLen = (int)Math.Min(payloadLen, (uint)mip0Bytes);
        if (copyLen <= 0) return false;
        Buffer.BlockCopy(psg.Data, (int)payloadOff, bc, 0, copyLen);

        return TryDecodeBc(bc, width, height, fmt, out tex);
    }

    private static bool TryDecodeXbox(
        PsgReader psg, PsgReader.DictEntry texStruct, PsgReader.DictEntry fallbackBr, long texOff, out CpuTexture tex)
    {
        tex = default;
        int fcOff = (int)texOff + 0x1C;
        if (fcOff + 24 > psg.Data.Length) return false;
        if (!XenosUntiler.TryParseFetchConstant(psg.Data.AsSpan(fcOff, 24), out var desc)) return false;

        PsgReader.DictEntry br = fallbackBr;
        int prev = texStruct.Index - 1;
        if (prev >= 0 && prev < psg.DictEntries.Count && psg.DictEntries[prev].IsBaseResource)
            br = psg.DictEntries[prev];

        long payloadOff = psg.MainBase + br.Ptr;
        if (payloadOff < 0 || payloadOff + br.Size > psg.Data.Length) return false;

        byte[] linear = XenosUntiler.UntileMip0(psg.Data.AsSpan((int)payloadOff, (int)br.Size), desc);
        CompressionFormat fmt = desc.Format switch
        {
            XenosUntiler.BcFormat.Bc1 => CompressionFormat.Bc1,
            XenosUntiler.BcFormat.Bc2 => CompressionFormat.Bc2,
            XenosUntiler.BcFormat.Bc3 => CompressionFormat.Bc3,
            _ => CompressionFormat.Bc3,
        };
        return TryDecodeBc(linear, desc.Width, desc.Height, fmt, out tex);
    }

    private static bool TryDecodeBc(byte[] bc, int width, int height, CompressionFormat fmt, out CpuTexture tex)
    {
        tex = default;
        try
        {
            var dec = new BcDecoder();
            ColorRgba32[] px = dec.DecodeRaw(bc, width, height, fmt);
            if (px.Length < width * height) return false;
            var rgba = new byte[width * height * 4];
            for (int i = 0; i < width * height; i++)
            {
                rgba[i * 4 + 0] = px[i].r;
                rgba[i * 4 + 1] = px[i].g;
                rgba[i * 4 + 2] = px[i].b;
                rgba[i * 4 + 3] = px[i].a;
            }
            tex = new CpuTexture(width, height, rgba);
            return true;
        }
        catch { return false; }
    }
}
