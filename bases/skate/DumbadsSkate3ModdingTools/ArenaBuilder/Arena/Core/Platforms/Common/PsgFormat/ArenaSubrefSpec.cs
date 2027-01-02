namespace Arena.Format;

//
// Spec for the Arena Subreferences section.
// Null when the PSG has no subrefs (e.g. texture).
//
public sealed record ArenaSubrefSpec(IReadOnlyList<ArenaSubrefRecord> Records);
