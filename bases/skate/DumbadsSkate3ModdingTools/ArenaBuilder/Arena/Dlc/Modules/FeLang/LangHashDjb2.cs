using System.Text;

namespace Arena.Dlc.Modules.FeLang;

// DJB2-style hash the FE language pack uses to look up HAL strings by id. Distinct
// from the lookup8 hash used for vault keys: seed (uint)-1 (0xFFFFFFFF), step
// ((h << 5) + h) + c. Matches the engine's HAL resolution at PPU bind time.
public static class LangHashDjb2
{
    public static uint Hash(string input)
    {
        ArgumentNullException.ThrowIfNull(input);
        uint h = uint.MaxValue;
        foreach (byte b in Encoding.ASCII.GetBytes(input))
            h = (h << 5) + h + b;
        return h;
    }
}
