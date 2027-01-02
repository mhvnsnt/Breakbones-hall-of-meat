#!/usr/bin/env bash
# Run in a scratch directory with SP01a, Heat and Mall staged read-only.
# Usage: bash compare.sh baseline-checkout baseline-build candidate-checkout candidate-build
set -euo pipefail
bench=$(dirname "$(realpath "$0")")
for tag in A B; do
    bash "$bench/capture.sh" "$1" "$2" "$tag"
    TRACE_TICK=1 bash "$bench/capture.sh" "$1" "$2" "$tag-trace"
    for level in SP01a Heat Mall; do
        root=$tag-t/$level
        mkdir -p "$root"
        for f in plain game zone0 zone.levels chapter.tsv; do
            if [[ -e "$level/$f" ]]; then ln -sfnT "$PWD/$level/$f" "$root/$f"; fi
        done
        "./$tag" "$level" 120 hash | awk '/^[0-9]+ / {print $1,$4}' > "$root/hashes"
        test "$(wc -l < "$root/hashes")" -eq 120
        "./$tag-trace" "$root" 120 time > "$root/ticks"
        if [[ $tag == B ]]; then
            for file in hashes awake.bin matrix.bin xform.bin quat.bin results.bin; do
                cmp "A-t/$level/$file" "$root/$file"
            done
        fi
    done
    shift 2
done
