namespace Arena.Collision.Math;

//
// Alignment helpers for PSG layout. Python align/align_qw parity
// (Collision_Export_Dumbad_Tuukkas_original.py 105-111).
//
public static class AlignmentHelpers
{
    // Align n to the next multiple of a. (n + (a-1)) & ~(a-1).
    public static long Align(long n, int a)
    {
        if (a <= 0) throw new ArgumentOutOfRangeException(nameof(a));
        return (n + (a - 1)) & ~(a - 1L);
    }

    // Align to 16 bytes (quad-word). (n + 15) & ~15.
    public static long AlignQw(long n) => (n + 15) & ~15L;
}
