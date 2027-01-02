namespace Arena.Format;

// A single RW object to be written into the arena.
public sealed record ArenaObjectSpec(byte[] Data, uint TypeId)
{
    //
    // True if this is a BaseResource (0x00010030..0x0001003F). BaseResource dict ptr is offset from the
    // first BaseResource region; others use absolute file offset.
    //
    public bool IsBaseResource => 0x00010030 <= TypeId && TypeId <= 0x0001003F;

    // Object alignment (default 0x10).
    public uint Alignment { get; init; } = 0x10;
}
