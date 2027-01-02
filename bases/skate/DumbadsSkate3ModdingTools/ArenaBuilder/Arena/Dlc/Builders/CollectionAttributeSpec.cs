namespace Arena.Dlc.Builders;

// Per-attribute metadata for a VLT collection row (key/type, instance flags,
// optional explicit hash) that the VLT writer needs alongside the packed Blob.
//
// FieldKeyHashOverride: when non-null, write this 64-bit hash verbatim instead
// of recomputing from KeyName. For legacy rows whose stored hashes don't match
// the canonical Hash(KeyName).
public sealed record CollectionAttributeSpec(
    string KeyName,
    string TypeName,
    uint Data,
    byte NodeFlags,
    byte InstanceFlags,
    ulong? FieldKeyHashOverride);
