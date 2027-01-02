namespace Arena.Platforms.Xbox;

//
// Xbox 360 (.rx2) RW arena constants. Deltas vs PS3 (docs/X360_Port_Deltas.md):
// arena magic tag "xb2\0" not "ps3\0"; BaseResource 0x00010031 (x360+wii) not PS3's 0x00010034;
// sections offset 0xAC not 0xC0; graphics_baseresource_size at file+0x54 not +0x6C.
// All other RW type IDs (Pegasus/Collision/Graphics) are platform-agnostic:
// Common.PegasusRwConstants + Common.RwTypeIds.
//
public static class XboxRwConstants
{
    // x360 BaseResource RW type ID (also wii). Stamped in dict entries holding raw
    // vertex/index/texture payload.
    public const uint BaseResource = 0x00010031u;

    // 3-byte ASCII platform tag after "\x89RW4" in the arena magic.
    public static readonly byte[] MagicPlatformTag = { (byte)'x', (byte)'b', (byte)'2', 0x00 };

    // file offset of sections descriptor block (0xC0 on PS3).
    public const int SectionsOffset = 0xAC;

    // file offset of total-graphics-disposable-size u32 (0x6C on PS3).
    public const int GraphicsBaseResourceSizeOffset = 0x54;
}
