namespace Arena.Format;

//
// One subreference record (8 bytes): encoded objectId and offset within that object.
// objectId follows runtime Unfix/Fixup semantics:
// - same-arena dict index, or
// - packed external reference: (section << 22) | index.
//
public readonly record struct ArenaSubrefRecord(uint ObjectDictIndex, uint OffsetInObject);
