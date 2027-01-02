# The memory that is left on the console in each part of the chapter, with the real menus of the release below (COMPUTED): the heap of every
# tick of one play of the whole chapter at the reading speed of the console, and the dearest page of the menus. A pause can change the
# fights after it, so the pages come from three more plays, each with a pause every 1000 frames of its third of the chapter. No console has played the chapter yet, so the surest figure of
# the reference stands for all its parts (tools/menu_memory/README.md).
source $RECIPE/env.sh; F=$O/$CHAPTER; M=$SRC/tools/menu_memory; R=$WORK/memory
rm -rf $R; frames=${CHAPTER_FRAMES:-30000}; stops=$(seq -s, 500 1000 $frames)
play() { nice python3 $SRC/tools/chapter_play.py $SRC/$GAME $CHAPTER $H/me_auto_player $S/data $F "$@" --menus $BASE/stage/out/menus; }
mkdir $R; play $R > $R.log & whole=$!
for q in 0 1 2; do play $R/pages$q --stops $(seq -s, $((q*frames/3+500)) 1000 $(((q+1)*frames/3))) & done
r=0; wait $whole || r=1; cat $R.log; wait; [ $r = 0 ]
static=$(python3 -B $M/static_growth.py $BASE/vita/eboot.bin)
heap=$(grep -o 'AMR_VITA_HEAP_MIB=[0-9]*' $RECIPE/build.sh | head -n 1 | cut -d= -f2)
python3 -B $M/menu_table.py $R $stops $R/table.tsv $heap $static $M/reference.tsv unmeasured
# Video memory: the levels with HUD and cast, then the dearest page of the menus on top (1 MB, MEASURED on the host)
free=$(python3 $SRC/tools/deploy/level_pack.py $SRC/$GAME $CHAPTER $H $F --check | sed -n 's/^cdram .*largest_free=//p')
echo "VIDEO MEMORY, COMPUTED: $free bytes free in $CHAPTER, $((free - 1048576)) with the objectives open"
[ $((free - 1048576)) -ge 1048576 ]
