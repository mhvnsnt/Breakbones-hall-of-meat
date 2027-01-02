# the staged folder of the chapter of chapter-cook.sh, and its level pack
source $RECIPE/env.sh; F=$O/$CHAPTER
python3 "$RECIPE/merge.py" $F $G/$CHAPTER $(ls -d $S/zone*/ | sed "s|\$|$CHAPTER|")
rm -rf $F/pack.*; python3 "$SRC/tools/deploy/level_pack.py" "$SRC/$GAME" $CHAPTER $H $F $S/chunks > level-pack.log 2>&1 || { tail -5 level-pack.log; exit 1; }
tail -3 level-pack.log
# The loose cook remains available for the other release checks.
if [[ -n ${ME_MEPAK_OUT:-} ]]; then
    bash "$RECIPE/mepak.sh" "$H" "$F" "$ME_MEPAK_OUT/${F##*/}"
fi
