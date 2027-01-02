namespace Arena.Collision;

//
// SurfaceID encode/decode. Port of Collision_Export_Dumbad_Tuukkas_original.py 51-79. Used when writing
// triangle surface IDs.
//
public static class SurfaceIdHelper
{
    // Encode SurfaceID from component bitfields. audio 0-127, physics 0-31, pattern 0-15.
    public static int EncodeSurfaceId(int audio, int physics, int pattern)
    {
        return (audio & 0x7F) | ((physics & 0x1F) << 7) | ((pattern & 0x0F) << 12);
    }
}
