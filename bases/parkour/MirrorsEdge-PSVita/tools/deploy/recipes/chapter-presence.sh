# the package of one chapter is whole, its bodies and collision are of this program, and the cook saw every actor of its levels
source $RECIPE/env.sh; rc=0
python3 $RECIPE/complete.py --chapter $CHAPTER --survey $S/survey/chapters.tsv $O $(python3 $SRC/tools/me_languages.py voices $COOK_DATA/game --languages "$LANGUAGES") || rc=1
python3 $RECIPE/signed.py check $H $S $O || rc=1
python3 $SRC/tools/presence_check/loose_meshes.py $S/data/plain $S/table.tsv ${CHAPTER^^} $O/$CHAPTER/characters $O/$CHAPTER/[EL]*/scene || rc=1
exit $rc
