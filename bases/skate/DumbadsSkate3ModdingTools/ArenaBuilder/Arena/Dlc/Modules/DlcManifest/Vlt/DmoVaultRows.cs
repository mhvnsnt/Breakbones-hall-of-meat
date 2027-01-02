using System.Buffers.Binary;
using Arena.Dlc.Builders;

namespace Arena.Dlc.Modules.DlcManifest.Vlt;

// Self-contained custom-DMO vault rows. Registers a DMO for both the in-game
// dropper/park-placement palette and world static census spawn, authored into
// the DLC's own vlt (rows merge into base collections at load, same mechanism
// as our world/challenge/race rows).
//
// Data-anchored to skatercollections.vlt XML dumps (Schema/dmo_models.xml,
// Schema/fe_park_demo_models.xml, Schema/dmo_banks.xml and stock rows
// dmo_models/{default,objects,smackables}, fe_park_demo_models/*).
// See memory dmo-full-registration-recipe.
//
// Physics is behavior-class-by-inheritance: Parent="default" = dynamic rigid-body
// pushable (kegs/cones/carts/boxes; IsStatic=false, IsTerrain=false).
// Parent="objects" = static solid, "terrain*" = terrain, "smackables" = light
// knockable. Numeric mass/inertia lives in the DMO's own rx2 (DMOData 0x00EB001D
// + Assembly 0x00EB0023), not in these rows.
public static class DmoVaultRows
{
    // dmo_models field-key hashes (raw, from Schema/dmo_models.xml; game stores
    // these as Hash_* since the canonical key strings weren't in the dehash table
    // when EA shipped).
    private const ulong NameFieldHash = 0x942AB8AEE4B414EDUL;   // Hash_942AB8AEE4B414ED, display name (Text)

    // dmo_banks single Text field: bank asset name (e.g. "DMO_Global").
    private const ulong BankNameFieldHash = 0xBE88128A30BE926EUL; // Hash_BE88128A30BE926E

    // 8-byte big-endian UInt64 blob (AssetID / modelID storage). PS3/X360 are
    // big-endian; the vault stores >4-byte scalars as pointer-backed blobs.
    private static byte[] U64Be(ulong value)
    {
        var b = new byte[8];
        BinaryPrimitives.WriteUInt64BigEndian(b, value);
        return b;
    }

    // dmo_models/<key>: model registry row. Layout key = AssetID (UInt64, the rx2
    // filename GUID). Minimal shipping shape = AssetID + name; everything else
    // inherits from parent. Parent="default" gives pushable rigid-body physics.
    public static CollectionBlob BuildDmoModelRow(
        BinPoolBuilder bin, string key, ulong assetId, string displayName, string parent = "default")
    {
        ArgumentNullException.ThrowIfNull(bin);
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        ArgumentException.ThrowIfNullOrWhiteSpace(displayName);

        // Layout: 8-byte AssetID (KeyShift=0, Count=1 per schema).
        uint layoutOff = bin.AddBlob(U64Be(assetId));
        uint namePtr = bin.AddString(displayName);

        return VltCollectionBuilder.BuildCollection(
            "dmo_models", key, parent, layoutOff,
            new CollectionAttributeSpec[]
            {
                // Text name: NF=0x40 pointer-backed with PtrN (PointerRawHash routes
                // through NfForType("Text")=0x40, NeedsPtrN registers the fixup).
                VltAttribute.PointerRawHash("Hash_942AB8AEE4B414ED", "EA::Reflection::Text", namePtr, NameFieldHash),
            });
    }

    // fe_park_demo_models/<key>: dropper/park-placement palette entry. Single attr
    // modelID (UInt64) = the DMO's distinct model guid (T03), which the rx2 bakes
    // into its identity chain and the engine parses to resolve the palette entry.
    // NOT the filename AssetID (T07); stock keeps the two distinct (cardboard:
    // modelID 0x00015d23...03 vs AssetID 0x000196b5...07). No layout. modelID is an
    // 8-byte scalar stored pointer-backed (NF=0x00 + PtrN), same shape as the
    // verified 8-byte world.FEMapIconOffset (Vector2) pattern.
    public static CollectionBlob BuildFeParkDemoModelRow(
        BinPoolBuilder bin, string key, ulong modelId, string parent = "default")
    {
        ArgumentNullException.ThrowIfNull(bin);
        ArgumentException.ThrowIfNullOrWhiteSpace(key);

        uint modelIdOff = bin.AddBlob(U64Be(modelId));

        return VltCollectionBuilder.BuildCollection(
            "fe_park_demo_models", key, parent, layoutOffset: 0u,
            new CollectionAttributeSpec[]
            {
                VltAttribute.PointerNoFixup("modelID", "EA::Reflection::UInt64", modelIdOff, 0x00),
            });
    }

    // dmo_banks/<key>: maps a district key to a bank asset name
    // (world/dmo/<bankName>/). Used for world static spawn; the world's
    // DMOBanks RefSpec array names the bank rows to load.
    public static CollectionBlob BuildDmoBankRow(
        BinPoolBuilder bin, string key, string bankName, string parent = "default")
    {
        ArgumentNullException.ThrowIfNull(bin);
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        ArgumentException.ThrowIfNullOrWhiteSpace(bankName);

        uint bankNamePtr = bin.AddString(bankName);

        return VltCollectionBuilder.BuildCollection(
            "dmo_banks", key, parent, layoutOffset: 0u,
            new CollectionAttributeSpec[]
            {
                VltAttribute.PointerRawHash("Hash_BE88128A30BE926E", "EA::Reflection::Text", bankNamePtr, BankNameFieldHash),
            });
    }
}
