#!/usr/bin/env bash
# Build the full translation units, then isolate the four probe entry points.
# Usage: bash arm.sh checkout host-build output
set -euo pipefail
src=$(realpath "$1")
build=$(realpath "$2")
out=$3
mkdir -p "$out"
bench=$(dirname "$(realpath "$0")")
sdk=${VITASDK:-$HOME/vitasdk}
export PATH="$sdk/bin:$PATH"
inc="$sdk/arm-vita-eabi/include"
cpp="$inc/c++/15.2.0"
[[ $(arm-vita-eabi-g++ -dumpfullversion) == 15.2.0 ]]
for cc in gcc clang; do
    compiler=(arm-vita-eabi-g++ -Wno-error=class-memaccess)
    if [[ $cc == clang ]]; then
        compiler=(clang++ --target=armv7a-none-eabi -nostdinc++ -isystem "$cpp"
                  -isystem "$cpp/arm-vita-eabi" -isystem "$inc" -Wno-error=mismatched-tags)
    fi
    for level in 3 2; do
        for mod in world skelmesh natives_anim natives_kynapse natives_gfx natives_audio; do
            obj=$out/$mod-$cc-$level
            "${compiler[@]}" -std=c++17 -D__vita__ -DME_VITA -DNDEBUG \
                -I"$src/src" -I"$src/src/core" -I"$build/generated" -mcpu=cortex-a9 \
                -mfloat-abi=hard -mthumb -mfpu=neon -ffp-contract=off -fno-fast-math \
                -ffunction-sections -fdata-sections -Wall -Wextra -Wcast-align -Werror \
                -Wno-error=cast-align -Wno-error=unused-parameter -Wno-error=unused-function \
                -O"$level" -c "$src/src/core/$mod.cpp" -o "$obj.o"
            arm-vita-eabi-objdump -drC "$obj.o" > "$obj.asm"
            arm-vita-eabi-readelf -A "$obj.o" | grep 'VFP registers'
            if grep -iE '\bvf(n?ma|n?ms)\b|waveout' "$obj.asm"; then exit 1; fi
            case "$mod" in
                world) symbols=(-e _ZNK3amr5World10next_awakeEj) ;;
                skelmesh) symbols=(-e _ZN3amr8mat4_mulERKNS_4Mat4ES2_
                                   -u _ZN3amr15mat4_from_xformERKNS_9BoneXformE
                                   -u _ZN3amr14quat_normalizeERKNS_4QuatE) ;;
                *) continue ;;
            esac
            arm-vita-eabi-ld -T "$bench/kernels.ld" --gc-sections "${symbols[@]}" "$obj.o" -o "$obj.elf"
            # Clang retains undefined names from discarded initializers.
            # Only calls to the local quaternion helper are expected.
            arm-vita-eabi-objdump -d "$obj.elf" > "$obj.dis"
            if grep -E '\b(bl|blx)\b' "$obj.dis" | grep -vE '<_ZN3amr(14quat_normalize|L10normalized)'; then
                exit 1
            fi
            if [[ $cc == gcc ]]; then test -z "$(arm-vita-eabi-nm -u "$obj.elf")"; fi
        done
    done
done
