# Optional packed releases

Run these commands from the repository root. Supply the usual base configuration,
then a single chapter configuration for the same commit. Give each its own work folder.

```sh
python3 tools/deploy/release.py "$BASE_CONFIG" "$COMMIT" --mepak
python3 tools/deploy/release.py "$CHAPTER_CONFIG" "$COMMIT" --mepak
```

Omit `--mepak` for the default loose release. The cook, presence checks, scene checks
and QA still use the loose files in `OUT`. Keep that tree for verification. After the
loose gates pass, the release builds the install tree in `WORK/mepak` and verifies
every member. The older `ME_MEPAK_OUT` export is disabled for this pass.

The final `mepak-play` gate uses the host player. For a base release it
runs the tutorial through C33, The Edge through both prologue zones to
SWAT_Response2, and Flight through Plaza, according to the chapters present.
Each run checks the checkpoint order, the final result and the fault counters.

For a separate chapter, the gate checks the base release ID, manifest and
archive hash. It links only `base.mepak` and the chapter archive into a
temporary card directory. Both archives are mounted there, so a loose file
or switch in a build folder cannot override their contents. The chapter
release still ships only its own files. If the base receipt describes a loose
release, the player uses `WORK/stage/data` with the packed chapter. A missing
or changed archive from a packed base stops the release. For standalone gate
runs, `ME_PACK_BASE` can name the base archive directly.

The player parses `chapter.tsv` before mounting anything, so the gate passes that
file from the verified cook as a command-line argument. The level pack and stripped
packages come from the archive. See `WORK/logs/mepak-play.log` for the result.
A failed play or a change to the packed files during play prevents the receipt.

* `base.mepak` provides the shared files, tutorial and both prologue zones at the data root.
* Each streamed chapter gets a separate archive such as `sp02.mepak`. Only these
  chapters undergo UPK stripping and collision rekeying. The archive retains all
  zone aliases of shared files and stores their content once.
* Films, switches and the app stay outside the archives. Each archive must fit in
  2,147,483,647 bytes. Keep the same runtime and cook revision throughout.

The installer selects the layout from the receipt. Its optional `--mepak` switch
refuses a loose receipt. Install the base first, then use the chapter configuration.
For a rehearsal, use an initialized **temporary card directory** for `CARD`.

```sh
python3 tools/deploy/install.py "$BASE_CONFIG" install --drive "$CARD" --mepak
python3 tools/deploy/install.py "$CHAPTER_CONFIG" plan --drive "$CARD"
python3 tools/deploy/install.py "$CHAPTER_CONFIG" install --drive "$CARD"
python3 tools/deploy/install.py "$CHAPTER_CONFIG" verify --full --drive "$CARD"
python3 tools/deploy/take-off-package.py "$CHAPTER_CONFIG" plan --drive "$CARD"
python3 tools/deploy/take-off-package.py "$CHAPTER_CONFIG" remove --drive "$CARD"
python3 tools/deploy/install.py "$BASE_CONFIG" verify --full --drive "$CARD"
```

**Allow space on the card for the old loose installation and all incoming
archives at the same time.** The installer keeps the old manifest and loose
files until every new archive passes read-back. It then removes matching
loose files and publishes the new manifest. Chapter removal checks hashes
before deleting anything and stops if a file was edited.

Rerun an interrupted install. On a mounted drive it compares the existing
`.part` prefix with the source, resumes at the last matching chunk and reads
the entire file back before renaming it. FTP restarts an interrupted file.
An edited loose override takes precedence at runtime. With archives enabled,
`verify --full` reports any loose file masking an archive member, including
an override absent from the manifest. A data-root
`loose_files.flag` keeps existing loose files during migration and disables
every archive at boot. It requires a complete loose installation to play.

Run the self-contained rehearsal with both host tools built. It creates its
own small fixture and temporary card, then interrupts the installer mid-copy.

```sh
ME_MEPAK_HOST="$PWD/build" python3 tests/tool/test_mepak_deploy.py -v
```
