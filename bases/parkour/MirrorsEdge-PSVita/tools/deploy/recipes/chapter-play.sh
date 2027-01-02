# the whole chapter, from its first checkpoint to its last, with its pack and the reading speed of the console
source $RECIPE/env.sh
nice python3 $SRC/tools/chapter_play.py $SRC/$GAME $CHAPTER $H/me_auto_player $S/data $O/$CHAPTER $WORK/route
