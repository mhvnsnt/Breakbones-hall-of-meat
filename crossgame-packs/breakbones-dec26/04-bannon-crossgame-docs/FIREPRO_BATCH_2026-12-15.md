# Alt-sources conversion batch: Fire Pro theme music 1/3 — 2026-12-15

Source: old `mhvnsnt/Bannon` (read-only, #718)
`alt-sources/firepro/Fire.Pro.Wrestling.World.v2.15.2/game/dlc_assets/theme_music/`
(60 UnityFS AudioClip bundles, 163,032,986 B). Only file-given names.

Landed: first 20 bundles `bgen_006`–`bgen_025` converted to Ogg Vorbis
(q5) in `assets/audio/firepro/theme_music/` (18,018,562 B). Method:
UnityPy 1.25.4 extraction, FSB5 decoded with FMOD (fmod_toolkit, NOSOUND
output), FFmpeg encode, ffprobe codec-verified; durations 33.6–54.3 s
match source AudioClip lengths (registry.json in folder, per-file source
blob SHA/bytes/SHA-256/duration).

Remaining: 40 bundles (`bgen_026`–`bgen_050`, `scp_bgm059`–`scp_bgm073`)
in batches 2–3, same route. Board % moves only on in-game play proof.

## Theme music batches 2–3 + firepromoter images — 2026-12-15 (lane C)

Theme music set complete: remaining 40 bundles (`bgen_026`–`BGEN_050`,
`scp_bgm059`–`scp_bgm073`; uppercase `BGEN_*` is the file-given `m_Name`
inside those bundles) converted same route, 38,919,464 B Ogg Vorbis q5,
registry updated to 60/60 entries. Commit 37fd6bd.

Firepromoter images complete: all 66 `dlc_assets/firepromoter/images/`
UnityFS Texture2D bundles (14,967,671 B with 66 `.manifest` sidecars)
extracted with UnityPy 1.25.4 to PNG in `assets/images/firepro/firepromoter/`
(45,933,857 B; 33 at 1280x720, 3 at 960x540, 30 at 500x280), reload-verified,
registry.json in folder with source blob SHA/bytes/dimensions/SHA-256.
Only file-given names.

Fire Pro denominators: source tree 7,808 files / 5,063,884,219 B.
Converted so far: theme_music 60/60 bundles, firepromoter images 66/66
bundles. Remaining: voices 5,030 bundles (77,075,797 B; wrestler_njp 3,798 +
wrestler_std 1,232), njpw_story1 2,345 files (821,346,151 B), main
FireProWrestlingW_Data 233 files (3,950,778,711 B, resources.assets split
40 pieces). Board % moves only on in-game play proof, still owed.
