#!/bin/sh
# Boots a fresh profile into gameplay and runs the smoke test.
# usage: tests/run_smoke.sh [build-dir] [out-dir]
set -e
BUILD=${1:-build/linux}
OUT=${2:-test-out}
rm -rf "$OUT" && mkdir -p "$OUT/nand"
cat tests/boot_to_gameplay.txt tests/gameplay_smoke.txt > "$OUT/script.txt"
"$BUILD/skateit" --log 3 --nand "$OUT/nand" --script "$OUT/script.txt" --shot-dir "$OUT" \
    --dump-audio "$OUT/audio.wav" > "$OUT/log.txt" 2>&1 || true
echo "screenshots: $(ls "$OUT"/*.png 2>/dev/null | wc -l), frame capture: $OUT/frame.txt"
grep -E "gesture|perf:|FATAL|\[E\]" "$OUT/log.txt" | tail -15
