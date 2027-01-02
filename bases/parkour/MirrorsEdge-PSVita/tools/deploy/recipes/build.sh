# host tools and tests, then the console build
set -euo pipefail  # the shell of the step does not reach this one: without it a failed compiler passes
export VITASDK=$VITA_SDK PATH=$VITA_SDK/bin:$PATH
[ -f $WORK/host/build.ninja ] || cmake -S $SRC -B $WORK/host -G Ninja -DCMAKE_BUILD_TYPE=Release
[ -f $WORK/vita/build.ninja ] || cmake -S $SRC -B $WORK/vita -G Ninja -DCMAKE_BUILD_TYPE=Release -DME_VITA=ON -DAMR_VITA_HEAP_MIB=272 -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
nice ninja -C $WORK/$1 -j${JOBS:-10}
if [ $1 = vita ]; then cmp $WORK/host/generated/collision_revision.h $WORK/vita/generated/collision_revision.h; fi
