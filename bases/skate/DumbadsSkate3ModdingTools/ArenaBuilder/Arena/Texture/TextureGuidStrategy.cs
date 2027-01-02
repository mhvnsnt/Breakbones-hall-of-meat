using Arena;
using Arena.Texture.Dds;
using System.IO.Hashing;
using System.Text;

namespace Arena.Texture;

//
// Canonical texture key and GUID derivation for the Skate 3 PS3 streamer.
//
public static class TextureGuidStrategy
{
    //
    // Bit 62 of the 64-bit asset GUID. Historically toggled to distinguish a small fallback from the
    // full copy; we no longer emit small fallbacks, but the mask stays to clear bit 62 on derived
    // GUIDs so mesh references remain stable against legacy data.
    //
    public const ulong FullVariantClearMask = 0x4000_0000_0000_0000UL;

    //
    // Full-variant mask for content-addressed GUIDs: clears bit 62 and HIDWORD bit 0
    // (0x0000_0001_0000_0000), the asset-manager entropy bit kept clear on every shipped texture GUID.
    //
    public const ulong ContentFullGuidMask = 0xBFFF_FFFE_FFFF_FFFFUL;

    //
    // Content-addressed full-variant GUID, derived from the encoded DDS (format + dimensions + mip
    // count + payload hash), so byte-identical content anywhere collapses to one GUID and one PSG.
    //
    public static ulong ContentAddressedFullGuid(DdsTextureInput dds)
    {
        if (dds == null) return 0;
        Span<byte> hash = stackalloc byte[16];
        XxHash128.Hash(dds.Payload, hash);
        string hashHex = Convert.ToHexString(hash).ToLowerInvariant();
        string key = $"{dds.Ps3Format:X2}|{dds.Width}|{dds.Height}|{dds.MipCount}|{hashHex}";
        return Lookup8Hash.HashString(key) & ContentFullGuidMask;
    }

    //
    // Stable texture key from GLB/material binding context.
    // Format: "glbFileStem/materialName/channelName/imageName".
    //
    public static string BuildTextureKey(
        string? glbFileStem,
        string? materialName,
        string? channelName,
        string? imageName)
    {
        string a = NormalizeToAscii(glbFileStem ?? "");
        string b = NormalizeToAscii(materialName ?? "");
        string c = NormalizeToAscii(channelName ?? "");
        string d = NormalizeToAscii(imageName ?? "");
        return $"{a}/{b}/{c}/{d}";
    }

    //
    // 64-bit full-variant GUID from the texture key. Bit 62 forced clear so it's always safe as a
    // mesh-channel reference.
    //
    public static ulong KeyToGuid(string textureKey)
    {
        if (string.IsNullOrEmpty(textureKey))
            return 0;

        ulong hash = Lookup8Hash.HashString(textureKey);
        return MakeFullVariantGuid(hash);
    }

    //
    // FE location-texture GUID as EBOOT computes it for menu thumbnails: 64-bit FNV-1a over
    // "{textureBaseName}.Texture", offset basis 0xCBF29CE484222325, prime 0x100000001B3.
    //
    public static ulong FeLocationBaseNameToGuid(string textureBaseName)
    {
        if (string.IsNullOrEmpty(textureBaseName))
            return 0;

        return Fnv1a64(textureBaseName + ".Texture");
    }

    // Full-resolution variant of guid (clears bit 62).
    public static ulong MakeFullVariantGuid(ulong guid) =>
        guid & ~FullVariantClearMask;

    // TOC name string from real texture PSGs: "0x{guidLowerHex}.Texture".
    public static string GuidToTocNameString(ulong guid)
    {
        return $"0x{guid:x16}.Texture";
    }

    // ASCII-normalizes so Lookup8Hash.HashString doesn't throw; non-ASCII becomes '?'.
    private static string NormalizeToAscii(string value)
    {
        if (string.IsNullOrEmpty(value)) return value;
        var sb = new StringBuilder(value.Length);
        foreach (char c in value)
            sb.Append(c <= 0x7F ? c : '?');
        return sb.ToString();
    }

    private static ulong Fnv1a64(string value)
    {
        const ulong offsetBasis = 0xCBF29CE484222325UL;
        const ulong prime = 0x100000001B3UL;

        string ascii = NormalizeToAscii(value);
        ulong hash = offsetBasis;
        for (int i = 0; i < ascii.Length; i++)
        {
            hash *= prime;
            hash ^= (byte)ascii[i];
        }

        return hash;
    }
}
