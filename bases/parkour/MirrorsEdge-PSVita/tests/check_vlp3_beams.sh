#!/usr/bin/env bash
# Usage: bash tests/check_vlp3_beams.sh BUILD SCENE.vsc [SCENE.vsc ...]
# Build me_sp01_cook first. Each scene needs its .vsc.vsl sidecar.
set -euo pipefail
if (( $# < 2 )); then echo "expected host build directory and scene files" >&2; exit 2; fi
root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
shift
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# This integration does not ship level packs. Use the real writer and its
# compact LOD representation from the streaming branch with our scene reader.
writer=${VLP3_REV:-321a6b173b64e010cc44e21c4ff9be658c48f991}
git -C "$root" archive "$writer" \
    tools/{level_budget.h,packed_image.h,scene_weld.h,me_stream_pack.cpp} \
    src/vita/{level_resident.h,level_pack.h,level_stream_gate.h,scene_lod_stream.h,scene_lod.cpp,scene_lod.h} \
    | tar -xf - -C "$tmp"

link=(-Wl,--gc-sections)
if [[ $(uname) == Darwin ]]; then link=(-Wl,-dead_strip); fi
# Use the host build's codecs, including LZO only when configured.
while IFS='=' read -r key value; do
    case "$key" in
        ME_LZO_LIBRARY:FILEPATH|AMR_LZ4_LIBRARY:FILEPATH|AMR_ZSTD_LIBRARY:FILEPATH)
            if [[ -f $value ]]; then link+=("$value"); fi ;;
    esac
done < "$build/CMakeCache.txt"
"${CXX:-c++}" -std=c++17 -O1 -fvisibility=hidden -ffunction-sections -fdata-sections \
    -I"$tmp/tools" -I"$tmp/src" -I"$root/src" -I"$root/src/core" -I"$root/tools" \
    -I"$build/generated" -I/opt/homebrew/include \
    "$root/tests/vlp3_beams.cpp" "$tmp/src/vita/scene_lod.cpp" \
    "$root/src/vita/scene_file.cpp" "$root/src/vita/scene_batch.cpp" \
    "$build/libamr_core.a" "${link[@]}" -lz -o "$tmp/check"
"$tmp/check" "$tmp/chunk" "$@"
