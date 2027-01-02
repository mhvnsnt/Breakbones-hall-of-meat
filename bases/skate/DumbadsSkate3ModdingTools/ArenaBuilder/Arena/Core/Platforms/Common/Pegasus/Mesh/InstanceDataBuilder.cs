using System.Buffers.Binary;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using static Arena.BinaryEncoding.BinaryEncodingHelpers;

namespace Arena.Pegasus.Mesh;

//
// InstanceData object. Per IDA pegasus::tInstanceData::Fixup (0x827E7878): tInstance has three
// encoded pointers at +0x80, +0x84, +0x88 (decoded via section/type table, same as TOC).
// documentation/cPres Documentation/InstanceData.txt and PsgFunctDocumentation/pegasus_tInstanceData_Fixup.
// +0x80 = m_pMaterial (encoded subref to RenderMaterialData slot; real files use 0x00800000 = subref 0).
// +0x84, +0x88 = second/third encoded ptr (0 = null for mesh-only).
//
public static class InstanceDataBuilder
{
    // Encoded subref for first material slot (RenderMaterialData @ Material[0]). Per real dumps and IDA.
    public const uint MaterialSubref0 = 0x00800000u;

    //
    // Computes the instance GUID exactly as this builder serializes it into tInstance[0].m_uiGuid.
    // Reuse this for TOC Instancesubref linkage so both GUIDs stay in sync.
    // Uses full 64 bits of MD5 to avoid collisions when multiple meshes/chunks are in the same cPres
    // (old formula used only low byte -> 256 max values -> duplicate filenames).
    //
    // boundsMin: Axis-aligned bounds minimum.
    // boundsMax: Axis-aligned bounds maximum.
    // vertexCount: Vertex count.
    // namespaceSuffix: Optional suffix so mesh and collision from the same GLB get different GUIDs (e.g. "mesh" vs "collision"). Pass null or empty for legacy behavior.
    public static ulong ComputeInstanceGuid(
        (float X, float Y, float Z) boundsMin,
        (float X, float Y, float Z) boundsMax,
        int vertexCount,
        string? namespaceSuffix = null)
    {
        string boundsStr = BuildPythonBoundsString(boundsMin, boundsMax, vertexCount);
        if (!string.IsNullOrEmpty(namespaceSuffix))
            boundsStr = boundsStr + "|" + namespaceSuffix;
        byte[] hash = MD5.HashData(Encoding.UTF8.GetBytes(boundsStr));
        return BinaryPrimitives.ReadUInt64BigEndian(hash.AsSpan(0, 8));
    }

    public static byte[] Build(
        (float X, float Y, float Z) boundsMin,
        (float X, float Y, float Z) boundsMax,
        int vertexCount,
        uint encodedPtrAt0x80 = 0x00800000u,
        uint encodedPtrAt0x84 = 0,
        uint encodedPtrAt0x88 = 0,
        string nameSuffix = "_Blender_Export_Collision",
        ulong? instanceGuidOverride = null,
        ulong guidLocal = 0xFFFFFFFFFFFFFFFFUL,
        string? explicitComponentName = null,
        uint instanceTypeId = 0xACB31C9AU,
        bool dmoStringTable = false)
    {
        // Python: bounds_str = f"{self.obj.bounds_min}{self.obj.bounds_max}{len(self.obj.vertices)}"
        // bounds_min/max are Python lists printed with ", " separators and float formatting.
        ulong guid = instanceGuidOverride ?? ComputeInstanceGuid(boundsMin, boundsMax, vertexCount);

        var blob = new List<byte>();
        // m_TypeID: the arena-load dispatch key read by cProcessArenaAsset::ProcessInstanceList (Skate2
        // @0x832c8908). Default 0xACB31C9A = Environment/static-mesh (correct for world tiles). A DROPPER DMO
        // MUST be 0x06D051D1 (kAssetType_Instance_LivingWorld) or ProcessInstanceList never AddPresRegistryAsset's
        // it -> the model isn't registered -> renders EMPTY + its half-built registry entry corrupts the dropper
        // teardown -> back-out hang. PROVEN: all 5 stock dmo_boxes use 0x06D051D1; our cube used the env default.
        blob.AddRange(BeU32(instanceTypeId));
        blob.AddRange(BeU32(1));
        // m_uiNumStrings: stock DMOs ship 3 (component chain + two empty strings + "undefined", with the
        // two trailing tInstance slots pointing at DISTINCT empty/undefined strings). A regular mesh
        // (Environment type) ships 2 and never runs the DMO string-registration, so it is unaffected.
        // A DROPPER DMO (LivingWorld type) DOES iterate m_uiNumStrings during AddPresRegistryAsset; our
        // old hardcoded 2 (with all three slots pointing at one "undefined") under-declared the string
        // table -> the registration walk over/under-ran -> heap/world corruption (giant plane, broken
        // camera/collision on reload). Verified vs stock dmo_boxes/dmo_misc: numStrings=3, str[1]/str[2]="".
        blob.AddRange(BeU32(dmoStringTable ? 3u : 2u));
        blob.AddRange(BeU32(0x20));
        blob.AddRange(BeU32(0xC0));
        while (blob.Count < 0x20) blob.Add(0);
        for (int i = 0; i < 16; i++)
            blob.AddRange(BeF32(i % 5 == 0 ? 1f : 0f));
        blob.AddRange(BeF32(boundsMin.X));
        blob.AddRange(BeF32(boundsMin.Y));
        blob.AddRange(BeF32(boundsMin.Z));
        blob.AddRange(BeF32(0));
        blob.AddRange(BeF32(boundsMax.X));
        blob.AddRange(BeF32(boundsMax.Y));
        blob.AddRange(BeF32(boundsMax.Z));
        blob.AddRange(BeF32(0));
        // On-disk tInstanceData layout (verified against stock DIST_SkateSchool arenas 102/103 AND
        // IDA pegasus::tInstanceData::Fixup @0x82d173f8 in sk82_na_zd.xex):
        // +0x20 Matrix44 (offset stored at +0x0C), +0x60 bbox, +0x80 m_uiGuid (8 B),
        // +0x88..+0x9F = SIX 0xFFFFFFFF (six null handle/override fields the engine inits to -1),
        // tInstance[] array begins at +0xA0 (Fixup reads matrixOffset+132 = +0xA4, minus one dword).
        // Each 40-byte tInstance element:
        // +0x00 objId -> IdToObject (model/material link), +0x04/+0x08 objId (0=null),
        // +0x0C/+0x10/+0x14/+0x18 = FOUR string-table offsets, every one asserted NON-NULL by
        // Offset2Addr and patched with +=ptr. Stock points +0x0C at the component name and
        // +0x10/+0x14/+0x18 all at "undefined". Writing 0 here makes the engine resolve them to
        // the object header (garbage) -> instance binds wrong -> mesh never draws.
        blob.AddRange(BeU64(guid));               // +0x80 m_uiGuid
        blob.AddRange(BeU64(guidLocal));          // +0x88 m_uiGuidLocal (DMO: = AssetID, links mesh to DMO; else -1)
        blob.AddRange(BeU64(0xFFFFFFFFFFFFFFFF));  // +0x90..0x97
        blob.AddRange(BeU64(0xFFFFFFFFFFFFFFFF));  // +0x98..0x9F  (six 0xFFFFFFFF total, matches stock)
        blob.AddRange(BeU32(encodedPtrAt0x80)); // +0xA0: tInstance[0] objId (model dict id; stock = 0x0A)
        blob.AddRange(BeU32(encodedPtrAt0x84)); // +0xA4: objId (0 = null)
        blob.AddRange(BeU32(encodedPtrAt0x88)); // +0xA8: objId (0 = null)
        blob.AddRange(BeU32(0xC0));  // +0xAC: m_Component string offset (to component name)
        blob.AddRange(BeU32(0));     // +0xB0: string offset -> "undefined", patched below
        blob.AddRange(BeU32(0));     // +0xB4: string offset -> "undefined", patched below
        blob.AddRange(BeU32(0));     // +0xB8: string offset -> "undefined", patched below
        blob.AddRange(BeU32(0));     // +0xBC: pad
        while (blob.Count < 0xC0) blob.Add(0);
        // Stock DMO models store their full identity chain here as the component name
        // (e.g. "zz_DMO_GLBL_Cube_0x2c70102000010000:0x...:0x<T03>:0x<T07>::0x<T07>"), which the
        // engine parses to register the model for the object dropper. A regular mesh/collision object
        // uses the generic "[0x<guid>]<suffix>" form instead.
        byte[] componentBytes = Encoding.UTF8.GetBytes(
            (explicitComponentName ?? $"[0x{guid:x16}]{nameSuffix}") + "\x00");
        blob.AddRange(componentBytes);

        void PatchSlot(int slot, uint off)
        {
            var ob = new byte[4];
            BinaryPrimitives.WriteUInt32BigEndian(ob, off);
            for (int i = 0; i < 4; i++) blob[slot + i] = ob[i];
        }

        if (dmoStringTable)
        {
            // Stock DMO string table (verified vs dmo_boxes/dmo_misc): after the component chain comes a
            // single empty string ("") then "undefined". str[1]/str[2] -> the empty string, str[3] ->
            // "undefined". numStrings=3 (chain + empty + undefined). Reproducing this exactly is what the
            // LivingWorld registration walk expects; the old all-"undefined" layout corrupted the walk.
            uint emptyOff = (uint)blob.Count;      // "" (single NUL)
            blob.Add(0);
            uint undefinedOff = (uint)blob.Count;  // "undefined\0"
            PatchSlot(0xB0, emptyOff);
            PatchSlot(0xB4, emptyOff);
            PatchSlot(0xB8, undefinedOff);
            blob.AddRange(Encoding.UTF8.GetBytes("undefined\x00"));
        }
        else
        {
            // Regular mesh/collision (Environment type): three slots share one "undefined". numStrings=2.
            uint categoryOffset = (uint)(0xC0 + componentBytes.Length);
            PatchSlot(0xB0, categoryOffset);
            PatchSlot(0xB4, categoryOffset);
            PatchSlot(0xB8, categoryOffset);
            while (blob.Count < (int)categoryOffset) blob.Add(0);
            blob.AddRange(Encoding.UTF8.GetBytes("undefined\x00"));
        }
        while (blob.Count < 0x128) blob.Add(0);
        return blob.ToArray();
    }

    private static string BuildPythonBoundsString(
        (float X, float Y, float Z) boundsMin,
        (float X, float Y, float Z) boundsMax,
        int vertexCount)
    {
        // Produces: "[minX, minY, minZ][maxX, maxY, maxZ]{vertexCount}"
        // matching Python list __str__ formatting closely.
        return $"[{PyFloat(boundsMin.X)}, {PyFloat(boundsMin.Y)}, {PyFloat(boundsMin.Z)}]" +
               $"[{PyFloat(boundsMax.X)}, {PyFloat(boundsMax.Y)}, {PyFloat(boundsMax.Z)}]" +
               $"{vertexCount}";
    }

    private static string PyFloat(float v)
    {
        // Python float is double; use double formatting for closer parity.
        double dv = v;
        // Preserve "-0.0"
        if (dv == 0.0 && (BitConverter.DoubleToInt64Bits(dv) & (1L << 63)) != 0)
            return "-0.0";

        string s = dv.ToString("G17", CultureInfo.InvariantCulture).Replace('E', 'e');
        if (!s.Contains('.') && !s.Contains('e'))
            s += ".0";
        return s;
    }
}

