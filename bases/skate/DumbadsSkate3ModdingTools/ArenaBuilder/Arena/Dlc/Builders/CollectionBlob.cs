namespace Arena.Dlc.Builders;

// One serialized VLT collection row: key/class/parent identifiers plus the
// packed Blob bytes. Attributes and NeedsFixupMask are parallel arrays: each
// attribute's metadata, and whether its slot in Blob is a relative pointer the
// VLT writer must later patch with an absolute offset.
//
// RelativeOffset is mutable: the writer sets it once the row's position in the
// assembled VLT is known. Everything else is immutable.
public sealed class CollectionBlob
{
    public string Key { get; }
    public string ClassName { get; }
    public string Parent { get; }
    public byte[] Blob { get; }
    public CollectionAttributeSpec[] Attributes { get; }
    public bool[] NeedsFixupMask { get; }
    public int TypeCount { get; }
    public uint LayoutOffset { get; }

    // Final offset of this blob inside the assembled VLT, relative to the data
    // section base. Set by the writer; read by other rows resolving cross-refs.
    public int RelativeOffset { get; set; }

    public CollectionBlob(
        string key,
        string className,
        string parent,
        byte[] blob,
        CollectionAttributeSpec[] attributes,
        bool[] needsFixupMask,
        int typeCount,
        uint layoutOffset)
    {
        ArgumentNullException.ThrowIfNull(key);
        ArgumentNullException.ThrowIfNull(className);
        ArgumentNullException.ThrowIfNull(parent);
        ArgumentNullException.ThrowIfNull(blob);
        ArgumentNullException.ThrowIfNull(attributes);
        ArgumentNullException.ThrowIfNull(needsFixupMask);
        if (attributes.Length != needsFixupMask.Length)
            throw new ArgumentException(
                $"attributes and needsFixupMask must be the same length; got {attributes.Length} vs {needsFixupMask.Length}.",
                nameof(needsFixupMask));

        Key = key;
        ClassName = className;
        Parent = parent;
        Blob = blob;
        Attributes = attributes;
        NeedsFixupMask = needsFixupMask;
        TypeCount = typeCount;
        LayoutOffset = layoutOffset;
    }
}
