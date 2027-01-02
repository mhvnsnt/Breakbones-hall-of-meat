#!/usr/bin/env bash
# Optional final pass after all loose cooks (including levels.vlp) and before
# manifest generation. Keep the original stage for cookers and qualification.
# Usage: mepak.sh HOST_BIN STAGED_CHAPTER NEW_OUTPUT_DIRECTORY
set -euo pipefail
host=$1
input=${2%/}
output=$3
chapter=${input##*/}
mkdir "$output"
"$host/me_strip_upk" --in "$input" --out "$output/stripped/$chapter" --rekey-alc
mkdir "$output/install"
"$host/me_pack_container" --root "$output/stripped/$chapter" --out "$output/install/$chapter.mepak" --verify
# The video decoder needs a real path. Flags and save data are local to the
# installation. Manifest and receipt generation belongs to the installer.
while IFS= read -r -d '' file; do
    target="$output/install/$chapter/${file#"$input/"}"
    mkdir -p "$(dirname "$target")"
    cp "$file" "$target"
done < <(find "$input" -type f -iname '*.mp4' -print0)
