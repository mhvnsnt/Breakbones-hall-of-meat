# Mirror's Edge persistent profile and menu layer

`src/core/me_save.*` and the optional profile path in `src/core/me_hud.*` are
self-contained. They do not require changes to the VM, world, parkour, or
checkpoint systems. The intended Vita directory is:

```text
ux0:data/MirrorsEdge/save/profile.sav
```

Normal startup uses the retail title and pause menus when the installed
`menus.meup` is readable. **[SELECT] Vita Settings** opens the graphics,
language and update controls. Language changes are available only at the
title. During play SELECT opens objectives. Films hide the settings badge.

Place `old_menus.flag` in the data root to force the built-in menus. It takes
precedence over `real_menus.flag`, which opts a direct boot into retail menus.
Missing menu data or a pending recovery also selects the built-in title.
With Option A, a new player can open the chapter list on the first visit
to the retail main menu. As soon as a chapter is installed, the live scene
enables `LoadLevelButton` and the `TdMaps` list offers the installed rows.
This needs no checkpoint or completed training. Browsing creates or changes
neither `profile.sav` nor `settings.sav`. Artwork, videos and music still
depend on the retail `LevelsOpen` bits (1001). The installation mask stays in memory.

## Profile binary format v1

`profile.sav` is exactly 144 bytes, little-endian, deterministic, and padded
with zeroes. No host struct layout, pointer, or endian-dependent value is
written.

| Offset | Size | Contents |
| --- | ---: | --- |
| 0 | 4 | ASCII `MEP1` |
| 4 | 2 | Format version, uint16, currently `1` |
| 6 | 2 | Reserved, zero |
| 8 | 4 | Total file size, uint32, currently `144` |
| 12 | 4 | IEEE CRC32, uint32. The CRC covers the complete file with these four bytes treated as zero. |
| 16 | 1 | `MePerfMode`: `0` Performance60, `1` Quality30 |
| 17 | 1 | `0` for French, `1` for every other language. The name of the one that the player chose is in `settings.sav` (`core/me_language.h`) |
| 18 | 1 | Look sensitivity in tenths, `5..20` for `0.5..2.0` |
| 19 | 1 | Flags: bit0 invert Y, bit1 subtitles, bit2 dot reticle, bit3 SP00 complete, bit4 saved pawn pose valid |
| 20 | 1 | Audio volume, `0..100` in steps of 10 |
| 21 | 1 | Best completed SP00 challenge index/byte |
| 22 | 1 | `MeChapter`: `0` SP00, `1` SP01 |
| 23 | 1 | Reserved, zero |
| 24 | 4 | `total_play_seconds`, uint32 |
| 28 | 1 | Checkpoint byte length, `0..64` |
| 29 | 3 | Reserved, zero |
| 32 | 64 | Checkpoint name bytes, zero-padded |
| 96 | 16 | Saved pawn `x,y,z,yaw` as four little-endian IEEE-754 float32 values when valid; otherwise all zero |
| 112 | 32 | Reserved, zero |

The table offsets above are absolute file offsets. Payload-relative layout is
kept in `me_save.cpp` next to the encoder and decoder; do not edit one without
the other. Unknown versions, wrong sizes, bad magic, nonzero reserved bytes,
out-of-range enum/range bytes, nonzero padding, non-finite poses, and CRC
mismatches are rejected.

`me_perf_video_mode()` exposes the rendering metadata:

| Mode | Internal target | Frame pacing |
| --- | --- | --- |
| `Performance60` | 960×544 | One refresh per frame, up to 60 FPS |
| `Quality30` | 960×544 | Two refreshes per frame, up to 30 FPS |

Both modes use the native 3D target and the same HUD. A change in the pause
menu takes effect on the next render job. Frames already queued keep the
previous interval. Actual cadence depends on simulation and GPU load.

## Atomic write and recovery contract

`save_me_profile(dir, profile, error)`:

1. retries any pending panel recovery and validates the profile;
2. creates missing parent directories (`sceIoMkdir` on Vita, `mkdir` on host);
3. writes all 144 bytes to `profile.sav.tmp`;
4. syncs and closes that temporary file;
5. if the current primary is complete and valid, copies it to
   `profile.sav.bak` through its own synced temporary file;
6. renames `profile.sav.tmp` to `profile.sav` and syncs the containing
   directory/device.

At startup, `boot_me_saves` checks the journal, then reads each pair
independently. A read error gets one retry. If exactly one copy is damaged
or still unreadable and the other is valid, the bad copy moves to
`<filename>.damaged` and the good copy loads immediately. The next save
can recreate the pair. A failed rename leaves that family read-only.
Each original name has one quarantine slot, including each backup and
`profile.sav.undo`. Copy the whole folder elsewhere before manual repairs.

Two missing generations mean a fresh start. With damaged or unreadable
files and no valid copy, the title explains which writes are disabled.
**Try again** rereads the card. **Play without saving** disables both
families until restart. **New Game** or **Reset settings** explicitly sets
aside the failed files first. A readable profile can still save checkpoints
when settings are locked. A later read error or a five-second queue timeout
fails that request and leaves the next checkpoint enabled.

A panel edit records the four before images and both expected fingerprints
(length and full CRC) in `profile.sav.undo`. Settings publish first. Removing
the journal and syncing the device commits the edit. Replay validates the
entire set before writing. Missing or torn targets can be restored. An
unrecognized valid generation, a broken journal or an older journal without
after fingerprints sends the journal to quarantine. If both startup reads of
the journal fail, it moves to `profile.sav.undo.damaged` and startup checks
the two save families normally. If the move fails, the journal stays in place
and the title offers **Try again** and **Play without saving**.

If a card fault interrupts both an edit and its rollback, the next checkpoint,
settings write or panel edit retries recovery before writing. A successful
retry lets that same request proceed. A failed replay keeps the journal and
blocks the write. Offline play leaves the journal untouched.

`reset_me_profile_progress()` clears only campaign/progress fields. Graphics,
language, camera, reticle, subtitles, and volume survive the reset.

## Menu flows

### Legacy mode

No `bind_profile()` call: the original pause and main menu item layout is
unchanged. This is the compatibility mode used by `test_me_hud`,
`test_me_vita_glue`, `tools/me_world.cpp`, and current `scene_app.cpp` glue.

### Built-in title with a profile directory

The first row starts training on a fresh profile and resumes a saved game
when one is available. The prologue and chapter selector depend on installation.

```text
MIRROR'S EDGE

Nouvelle partie / New Game               (Continuer / Continue with a save)
SP00 - Entraînement / SP00 - Training      ([OK] badge when complete)
SP01 - Prologue
Chapitre / Chapter
Options
```

The white panel, charcoal type, and `#D91E2A` Runner Vision bar are generated
as HUD rectangles. Saved SP00 completion and the active checkpoint name are
shown in the lower status area. Cross returns `Continue`, `StartSP00`,
`StartSP01`, `StartChapter`, or enters Options.

### Pause menu

A profile-bound pause contains Resume, checkpoint restart when available,
Restart, Options, and Quit. The resume-only tutorial mode keeps its restricted
flow but still exposes Options. Circle/Start resumes as before.

### Options submenu

Options is reachable from both Main and Pause. Up/Down selects; Left/Right or
Cross edits; Circle/Start returns to the originating menu.

| Row | Values |
| --- | --- |
| Mode graphique / Graphics mode | 60 FPS (unlocked) ↔ 30 FPS |
| Langue / Language | Installed languages, title only |
| Sensibilité / Sensitivity | 50% to 200%, 10% steps |
| Axe Y inversé / Invert Y axis | Non/Off ↔ Oui/On |
| Sous-titres / Subtitles | Oui/On ↔ Non/Off (also hides active captions immediately) |
| Réticule / Reticle | Point/Dot ↔ Aucun/Off |
| Volume audio / Audio volume | 0% to 100%, 10% steps |

Actions are appended after the legacy enum values: `Continue`, `Options`,
`PerformanceMode`, and `OptionChanged`. Language edits still return `Language`.

Language edits use the same transaction as the SELECT panel. A refused
edit keeps the previous language and shows the localized failure toast.
The update toggle lives in `settings.sav`. Other built-in controls update
the 144-byte profile.

## Verification surface

`tests/unit/test_me_save_hud.cpp` covers:

- deterministic roundtrip and exact 144-byte layout;
- nested directory creation and validation failures;
- backup fallback after CRC corruption and truncation;
- independent family locks, retry, offline play and explicit reset,
- rollback, stale journals, interrupted recovery and late read failures,
- FRA and INT options navigation;
- Performance/Quality toggling;
- sensitivity and volume clamping;
- Main → Options → Pause flow;
- immediate persistence and toast countdown;
- title/pause/options/toast rectangle bounds and `MeHudGxm` capacity.

With `ME_CAMPAIGN_DATA_ROOT` and `ME_MENUS_PACKAGES` set, the retail cases in
`tests/unit/test_me_menus.cpp` drive the title with the pad, open the chapter
and unlocks pages, and check that starting a game after a settings read error
preserves the unread file.

The GXM path keeps its display-list storage preallocated. `MeHudGxm::update`
rejects overflowing rect lists rather than partially rendering them, and the
unit test checks generated menus against `MeHudGxm::max_quads`.

## With the real menus

The scripts of the game own the options and the place in the story: they keep them in `settings.sav`, and what
`profile.sav` can hold is written there too. When the profile is read, `profile.sav` wins for an option that differs,
and the furthest checkpoint wins for the story. So both menus can take turns on one save. Volumes of music and voices,
brightness, contrast, difficulty, runner vision and the controller type exist only in `settings.sav`.
`tools/me_settings_check.py` and `tools/me_save_check.py` check it, on saves that they make themselves.
