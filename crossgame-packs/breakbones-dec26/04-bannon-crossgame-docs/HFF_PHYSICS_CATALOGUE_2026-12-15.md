# Human Fall Flat physics catalogue — 2026-12-15 (lane C)

Plain words: the physics material is still inside the split archive.
This batch finishes the partial tree accounting and records exact
denominators and the measured extraction route. No physics parameters
are claimed.

Source: old `mhvnsnt/Bannon` (read-only, #718) `alt-sources/human-fall-flat/`
45 files / 2,280,332,920 B: 24 split RAR parts (2,279,569,572 B;
part000-part022 at 99,000,000 B, part023 2,569,572 B) + partial/ 21 files
(763,348 B).

Landed: `assets/data/human-fall-flat/catalogue.json` (exact part manifest
with blob SHAs, partial completion contents, vol0 header parse summary).
Partial tree accounted 21/21: debugshortcuts 17 languages landed earlier,
BuildVersion.txt + Human_Data/app.info + Human_Data/boot.config landed
here, Human.exe (639,488 B) not landed (binary).

Measured extraction state: part000 is RAR4; sequential file-header parse
verified 499 entries (first 21 match partial/ sizes exactly, then
Human_Data/GI level lightmap data), stalling at offset 25,238,921.
Full reassembly was attempted and measured, not assumed: 99 MB blob
fetch truncates at 97,909,129 B (stream INTERNAL_ERROR, twice), this
machine has no unrar/7z binary and /tmp is 512 MB against a 2.28 GB
archive. Next ranked route: reassemble the 24 parts where >2.3 GB
scratch + unrar exist, UnityPy census of Human_Data levels/sharedassets
(Rigidbody / ConfigurableJoint / Collider counts), extract grab/ragdoll
parameters into assets/data/human-fall-flat/, coordinate with
M-Endorphin physics. Board % unchanged; play proof still owed.
