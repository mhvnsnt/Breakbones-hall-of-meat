# Mirror’s Edge Vita updates

**Options → Check for Updates** in the native menu defaults to On. The choice
lives in `settings.sav`. Changing it leaves the 144-byte `profile.sav` alone.
The optional PC menus preserve this preference. On a normal title boot,
`eboot.bin` starts `updater.self` once. Offline checks and network failures
return silently. Only **Yes** in the system dialog starts a download. Keep
the Vita powered on until installation finishes.

The updater runs in its own process without the game renderer. It uses two
2 MiB dialog surfaces in CDRAM, each aligned to 256 KiB. It drains the
display queue and detaches scanout before releasing the surfaces.
It releases curl, TLS and owned Net/NetCtl resources
after each transfer. LoadExec returns to a fresh game process with a
`--me-updater-done` argument. No updater worker or network library runs
during a chapter. Route, replay, direct chapter, test-save and `tests/` boots
skip the check. Trial, test-switch and auto-player builds omit the helper.

## Build and publish

Use VitaSDK with zlib and zstd. Set `-DME_VITA=ON -DME_VITA_UPDATER=ON`
for a release. This enables unsafe homebrew permissions to write the app and
LiveArea files. Only install trusted builds. CMake verifies pinned curl and
Mbed TLS packages in `ME_UPDATER_DEPS` (default `<build>/updater-deps`).
The default AUTO mode builds without the helper if downloads are unavailable.
OFF skips dependency setup. A package checksum failure stops the build.

Set `ME_VITA_APP_VER` for both executables and the SFO. The default `00.04`
is `v0.0.4`. Existing build trees keep their cached value. Reconfigure with
`-DME_VITA_APP_VER=00.04` for this release. Use `00.10` for `v0.1.0` and `01.00`
for `v1.0.0`. The two digits after the dot in `APP_VER` encode minor and
patch separately, so each must be in `0..9`. Tags ending in `-beta` or
`-rc` share the stable number. Publish a higher number to trigger another install.

The updater ignores drafts and releases marked `prerelease: true`, even
when the tag looks stable. It picks the highest compatible version among the ten most recent
[GitHub releases](https://api.github.com/repos/Anezium/MirrorsEdge-PSVita/releases?per_page=10).
Attach `me_vita.vpk` or a `MirrorsEdge*.vpk` with a portable filename.
The exact name wins, then alphabetical order. Keep the canonical download
URL. GitHub’s `sha256:` digest must match the entire VPK. Only an absent or
null digest allows a fallback to an attached `SHA256SUMS.txt` (16 KiB max)
with one matching line from `sha256sum me_vita.vpk`.

HTTPS uses TLS 1.2 or newer, peer and hostname verification, and the
[Mozilla roots](https://curl.se/docs/caextract.html) subset in `roots.h`.
Refresh the subset when certificate chains change. Every request and
redirect must use github.com, api.github.com, objects.githubusercontent.com,
release-assets.githubusercontent.com or github-releases.githubusercontent.com.
The digest relies on GitHub and repository access control.

## Package and recovery

Use vita-pack-vpk. Include a changed SELF at `eboot.bin` and a matching
`sce_sys/param.sfo` for `MEDGE0001` with integer `ATTRIBUTE2=12` for the
extended memory budget. Include `updater.self` to replace the helper.
Both the installed and incoming SFO must declare exactly `MEDGE0001`.
Limits are 512 regular files, 64 MiB downloaded and 128 MiB expanded.
Use stored or deflated entries, portable ASCII paths under 256 bytes
including the destination prefix, and matching local and central records.
Avoid extra fields, descriptors, encryption, comments and ZIP64.
The reader rejects traversal, links, special files, case collisions,
protected system paths, `save` and `savedata` directories, and save files. It checks every CRC.

The installer needs space for the download and staged files.
It stages under `ux0:data/MirrorsEdge/updater_tmp`,
moves replaced files to `ux0:data/MirrorsEdge/updater_bak` and installs only under
`ux0:app/MEDGE0001`. Omitted files stay in place. Icon and LiveArea contents
also go to `ur0:appmeta/MEDGE0001`, with staging and backups in the sibling
`MEDGE0001_updater_tmp`. The SFO and executable move last. Both volumes are
flushed and every installed file is read back and hashed before cleanup.
Saves in `ux0:data/MirrorsEdge/save/` and cooked packs stay outside the transaction.

From v0.0.4, CMake puts the [cooked data revision](engine/format-cooked-file-identity.md)
in `cooked.rev` at the VPK root (64 lowercase hex bytes without a newline).
After download and verification, the installed helper compares the staged file
with its own compiled revision before unmounting or replacing anything. A missing,
malformed or different marker cancels the update and directs the player to the
matching ME-Setup and VPK. The helper assumes the installed game and data match.
It does not scan packs or repair a partial installation.

The marker tracks AMB1, ACC1, collision source signatures and ANP1, plus the
writers and layouts for scenes and LODs (VSC/VSL), textures (VTX1/VTP1), level
packs (VLP), mirrors (VMR4) and draw reach (VDR1). ALC images retain their own
keys. A match says nothing about compatibility of VSK meshes, UI, audio or
particle files. Check those formats separately before offering an automatic update.

Ship `updater.self` with each OTA release. The helper checks the game version on
launch. The installed v0.0.3 helper ignores `cooked.rev` and can skip v0.0.4
entirely. The helper in the downloaded VPK only protects subsequent updates.
Keep incompatible builds out of the v0.0.3 automatic feed, for example by
using an asset name outside the recognized patterns and documenting manual setup.

Each rename is atomic on its volume. A failed operation rolls back in reverse
order, including new files and directories. After an interrupted download,
the next install removes the leftover `updater_tmp` tree and starts over if
`updater_bak` is absent or empty and no LiveArea backup remains. Only staged
`newN` files are disposable in the shared LiveArea scratch directory.

If `updater_bak` is nonempty or a LiveArea backup remains, the installer
stops and displays **Recovery required**. The mapping from numbered backups
to original paths was in memory. Keep the scratch directories and reinstall
a trusted VPK with VitaShell. Reopen from LiveArea if restart fails.

Run `python3.12 tests/tool/test_vita_updater.py --mutants --no-skip` offline
with a host C compiler and zlib. Run `amr_unit_tests --no-skip me_updater`
for the menu and save check.
