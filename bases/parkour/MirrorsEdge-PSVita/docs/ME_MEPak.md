# Compact Mirror's Edge stages

Run the normal cooks on the expanded PC packages. Keep that loose tree for the cookers and for live collision fallback. The compact stage needs cooked ALC3 collision, scenes, textures and sound. It keeps both the zone scenes and the VLP stream.

For a [packed release](../tools/deploy/MEPAK.md), reserve enough card space for **both the existing loose files and all new archives at once**. The installer only removes the old files once the archives have been copied and verified.

## Chapter packaging

Run the optional final pass **after** the last loose cook and **before** generating the install manifest. The ordinary loose release and QA recipes still use their original inputs.

```sh
bash tools/deploy/recipes/mepak.sh build "$OUT/sp01b" "$WORK/flight-pack"
```

For a release run, set `ME_MEPAK_OUT` to an existing absolute output directory. The Flight QA recipe and the chapter pack recipe then run the same pass in a fresh subdirectory named for the chapter. Flight waits until QA because its level pack is made after the loose merge.

The recipe builds a fresh `stripped/sp01b` tree for comparison and an `install/sp01b.mepak` with chapter-relative paths. Only the install tree goes in the new manifest. Copy any installation-specific flags separately. The recipe keeps MP4 films loose for SceAvPlayer. Leave saves, receipts, logs, route overrides and old manifests out of the input. Remove redundant IMA files only after confirming coverage in the cooked VAP banks.

The two tools also work independently.

```sh
build/me_strip_upk --in "$OUT/sp01b" --out "$WORK/small/sp01b" --rekey-alc
build/me_pack_container --root "$WORK/small/sp01b" --out "$WORK/card/sp01b.mepak" --verify
```

* Give the stripper a complete chapter, including all providers. It requires a fresh destination outside the source. It also accepts a single input and output package for inspection. Use `--keep-static-mesh` to preserve the native mesh data. A failed stage is incomplete and must be discarded.
* Version 7 collision files are validated against the original package sizes and SHA-256 digests. The stripper signs the new sampled source indices, removes the obsolete ME wide-index suffix, preserves volume keys and updates the front length and checksum. It does not convert other collision versions or update the collision algorithm. Cook again if the placement inputs or algorithm change.
* The AMB1 cooker runs on the output packages with one stamp derived from the ordered output digests. All providers use this stamp. Use the same core revision for runtime and cookers. For a loose baseline with the same revision and original UPKs, add `--refresh-only` to the stripping command.
* To pack common data, pass a separate root with paths such as `game/Engine/Config` and `plain/Core.upk` to the packer and name the result `base.mepak`. Keep the tutorial and prologue under their usual directories in the base. The runtime mounts base at the data root and story packs at the corresponding chapter directory. It probes chapter contents during validation and remounts the selected chapter for play.
* Loose files override entries. A loose `loose_files.flag` in the data root disables archive mounting at startup. Removing a pack does not create loose assets.

## Format and checks

MPK1 stores little-endian records defined in `src/core/vfs.h`. The CRC covers the first 56 bytes plus the entry, payload, block and path tables. Paths preserve spelling for enumeration. Lookup folds ASCII case and checks the full path after binary search. SHA-256 deduplication happens at cook time. A VAP, VTP or AMB alias forces its shared payload to RAW. Other files use independent 64 KiB LZ4HC blocks when they save more than four percent. Each block CRC covers its stored bytes. RAW payloads rely on install verification. The format limits one archive to INT32_MAX bytes.

Two shared decode slots each hold 64 KiB of input and two 64 KiB decoded blocks. Open package handles do not each retain a decode buffer. RAW reads bypass both slots. Positional reads use the archive descriptor directly. Removing a mount leaves existing readers valid.

```sh
ME_MEPAK_FLIGHT="$WORK/card/sp01b.mepak" build/amr_unit_tests --no-skip mepak_vfs
ME_STRIP_SOURCE="$OUT/sp01b" ME_STRIP_STAGE="$WORK/small/sp01b" build/amr_unit_tests upk_stripper
python3 tests/tool/check_mepak_flight.py build/me_auto_player "$DATA" "$OUT/flight.route" \
    "$WORK/baseline/sp01b" "$WORK/small/sp01b" "$WORK/card/sp01b"
```

The last path must be absent beside the archive. The retail VFS test checks the chapter as the menu does, then compares the full scene hashes to the VLP3 directory. The Flight check compares player and camera tick traces, actor render-time hashes on each tick, periodic complete world hashes and the final world hash for seeds 1–3. It requires the Plaza checkpoint and zero deaths. The host cannot measure console boot time or heap headroom.

The comparison uses the recorded I/O timings in `tools/routes/flight.console-stream.txt` for every view. A speculative read can finish on a different tick even when replaying the same archive on an unpaced host. Set `ME_STREAM_CONSOLE` to another timing file to test another schedule. Set it to the empty string to investigate unpaced host timing.


## Flight size measurement

The g20 staged Flight chapter contained 2,238 files, including 239 expanded UPKs, nine zone scenes with sidecars, 1,310 loose textures and the level pack. The A2 run kept every zone fallback. This input contained no IMA files. Counts below use file lengths in bytes.

| Stage | Bytes |
| --- | ---: |
| Original loose chapter | 3,932,322,876 |
| Stripped and recooked | 2,074,037,529 |
| Unique content before compression | 1,354,321,206 |
| Verified MPK1 including tables and alignment | 719,587,152 |

The archive maps 2,238 paths to 1,732 payloads. Of these, 67 are AMB payloads shared by 239 paths and 61 are ALC payloads shared by 161 paths. The combined saving was 3,212,735,724 bytes (81.70%). Results depend on the input cook and the amount of duplicate content.

For the g21 runtime, the loose comparison refreshed AMB and collision keys on copies of the original UPKs. Each seed reached Plaza with zero deaths and 24 of 24 boot AMBs loaded in all three views. Player, camera and state trace files matched byte for byte per seed.

| Flight seed | Final frame | Final world hash |
| --- | ---: | --- |
| 1 | 16,983 | `4ab73412cb0345d4` |
| 2 | 16,962 | `f8a8a0f87f2d8488` |
| 3 | 17,027 | `d410ffdfca95ad2f` |
