namespace Arena.Format;

// PSG file format layout constants.
public static class ArenaFormatConstants
{
    // PSG file header size (192 / 0xC0).
    public const int HeaderSize = 0xC0;

    // Default sections-block size for mesh PSGs (384 / 0x180).
    public const int DefaultSectionsSize = 0x180;

    // Compact sections-block size for texture PSGs (156 / 0x9C).
    public const int CompactTextureSectionsSize = 0x9C;

    // Default file offset where objects start (576 / 0x240).
    public const int DefaultObjectsStart = 0x240;

    // Dictionary entry size (24 bytes).
    public const int DictEntrySize = 24;

    // Subref record size (8 bytes).
    public const int SubrefRecordSize = 8;

    // Default alignment for objects and buffers (16 bytes).
    public const int Alignment = 16;
}
