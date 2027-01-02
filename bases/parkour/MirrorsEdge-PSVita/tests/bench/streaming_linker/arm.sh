#!/usr/bin/env bash
# From a private scratch directory containing data/*.bin from load.cpp.
# Pass the baseline and candidate source roots. The SDK bin directory must be on PATH.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
common=(-mcpu=cortex-a9 -mfpu=neon -marm -mfloat-abi=hard -O3)
cpp=("${common[@]}" -std=c++17 -ffp-contract=off -fno-fast-math -ffunction-sections
     -fdata-sections -DME_VITA -DNDEBUG)
cc -O3 -shared -fPIC "$here/count.c" -o count.so
arm-vita-eabi-gcc "${common[@]}" -fno-builtin -fno-tree-loop-distribute-patterns \
    -c "$here/memory.c" -o memory.o
arm-vita-eabi-g++ "${cpp[@]}" -c "$here/string.cpp" -o string.o
build() {
    local dir=$1 src=$2
    shift 2
    mkdir -p "$dir"
    local part
    for part in package linker; do
        arm-vita-eabi-g++ "${cpp[@]}" -I"$src/src" -c "$src/src/core/$part.cpp" -o "$dir/$part.o"
    done
    arm-vita-eabi-g++ "${cpp[@]}" -I"$src/src" -fno-access-control "$@" \
        -c "$here/replay.cpp" -o "$dir/driver.o"
    # No CRT startup or exit in the emulator. The unmapped exit stub must never run.
    arm-vita-eabi-g++ "${common[@]}" -nostartfiles -Wl,--gc-sections,-Ttext=0x10000,-e,replay,-u,setup \
        -Wl,--defsym,__dso_handle=0,--defsym,_free_vita_newlib=0 -o "$dir/index.elf" \
        "$dir/driver.o" memory.o string.o "$dir/package.o" "$dir/linker.o" -lc -lgcc
}
build before "$1"
build after "$2" -DRESERVE_ARRIVALS
for f in data/*.bin; do
    python3 "$here/measure.py" "$f" before/index.elf after/index.elf
done
