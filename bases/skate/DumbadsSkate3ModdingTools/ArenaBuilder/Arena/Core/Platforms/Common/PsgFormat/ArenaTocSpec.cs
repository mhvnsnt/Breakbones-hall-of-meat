namespace Arena.Format;

//
// Spec for building a TableOfContents RW object.
// Entries can vary by PSG type (collision: fixed set; mesh: N materials + instances; texture: single entry).
// Per PSG Type DUMP: TOC Entry m_Name = offset from names offset (m_pNames).
//
public sealed record ArenaTocSpec
{
    public required IReadOnlyList<ArenaTocEntry> Entries { get; init; }

    //
    // Type map: each type ID and its start index in the TOC.
    // Null = derive from entries; empty array = texture (m_uiTypeCount = 0).
    //
    public (uint TypeId, uint StartIndex)[]? TypeMap { get; init; }
}
