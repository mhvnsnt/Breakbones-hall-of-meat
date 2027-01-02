#!/usr/bin/env bash
# Usage: capture.sh source-root build-dir output-binary (from a scratch directory)
set -eu
bench=$(dirname "$(realpath "$0")")
src=$(realpath "$1")
build=$(realpath "$2")
flags=(-std=c++17 -DAMR_FIGHT_DIAGNOSTICS -DAMR_TEST_SWITCHES -DAMR_WORK_COUNTS
       -I"$src/src" -I"$src/src/core" -I"$build/generated" -O3 -DNDEBUG -ffp-contract=off)
wrap=(-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=_Znwm,--wrap=_Znam)
if [[ ${TRACE_TICK:-0} == 1 ]]; then
    sed '/^size_t World::next_awake(size_t slot) const {/a\    extern void trace_slots(unsigned, unsigned, const uint64_t*, unsigned); trace_slots(slot, tick_list_.size(), tick_awake_.data(), tick_awake_.size());' "$src/src/core/world.cpp" > "$3-world.cpp"
    flags+=(-DTRACE_TICK "$3-world.cpp")
    wrap+=(-Wl,--wrap=_ZN3amr14quat_normalizeERKNS_4QuatE,--wrap=_ZN3amr15mat4_from_xformERKNS_9BoneXformE,--wrap=_ZN3amr8mat4_mulERKNS_4Mat4ES2_)
fi
g++ "${flags[@]}" "$bench/tick.cpp" "${wrap[@]}" "$build/libamr_core.a" -pthread -lzstd -llz4 -o "$3"
