# A package of one chapter, $CHAPTER, that goes on top of the release of the same commit ($BASE, its work folder): the way of cook.sh for
# the zones, the sounds and the people of a chapter whose levels come and go one by one, for a chapter of the table of the game.
source $RECIPE/env.sh; source $RECIPE/streamed.sh; L=$S/lzo; F=$O/$CHAPTER
ID=${CHAPTER^^}; X=$S/data
rm -rf out lzo graph survey data zone* audio-[A-Z]*; : > cook.started
python3 "$RECIPE/relink.py" me_sp01_cook me_cook_characters me_cook_captions > relink.log 2>&1
[ -x "$L/amr_scene_lod_build" ] || { echo "no amr_scene_lod_build beside me_sp01_cook: every scene cook needs it"; exit 1; }
mkdir -p $F $X/plain
# The table of this chapter also goes on the card (src/vita/me_chapter_table.h). The maps give its levels and checkpoints. The survey
# links each zone until no package is missing and cooks its collision once: these are the rows "asset" and "volumes", without which the
# game loads no loose package and opens no ladder. It also leaves the packages that every cook below reads.
python3 "$SRC/tools/me_chapter_table.py" $C/game/TdGame/CookedPC/Maps --table table.tsv > table.log 2>&1
MAP=$(awk -F'\t' -v id=$ID '$1=="chapter"&&$2==id{print $4}' table.tsv); [ -n "$MAP" ] || { echo "no chapter $ID in the table of the game"; exit 1; }
python3 "$SRC/tools/me_campaign_survey.py" $C $S/survey $L/me_sp01_cook $MAP --tasks collision --jobs ${JOBS:-4} > survey.log 2>&1 || { tail -3 survey.log; exit 1; }
mkdir $G; for d in plain texture-views; do [ ! -d survey/$MAP/$d ] || mv survey/$MAP/$d $G/; done
# The survey does not open the one loose package whose pictures the cook reads from a view. The name of the view is the hash of that
# package, so the one of the release below is the same file.
[ -d $G/texture-views ] || cp -al $BASE/stage/graph/texture-views $G/
cp survey/chapters.tsv $F/chapter.tsv; T=$F/chapter.tsv
zones=$(awk -F'\t' '$1=="chapter"{print $5}' $T); live=$(grep -c "^live" $T || true); [ "$zones" -gt 0 ]
ALL=$(for ((n=0;n<zones;n++)); do echo E$n; done; for ((n=0;n<live;n++)); do echo L$n; done)
# The voices: a level of the chapter has one more package for each language. STAGE_KIT has them for the first chapters only, so the
# player's own files give the others, and the banks read them beside the levels.
shopt -s nocaseglob nullglob
for l in $(languages voices "$C/game"); do for f in $C/game/TdGame/CookedPC/Maps/$ID/*_LOC_$l.upk; do
 [ -e $S/audio-plain/${f##*/} ] || python3 "$SRC/tools/me_unpack.py" -o $S/audio-plain "$f"; done; done >voices.log 2>&1
shopt -u nocaseglob nullglob
for f in $G/plain/*.upk; do [ -e $S/audio-plain/${f##*/} ] || ln -sf $f $S/audio-plain/; done  # -f: a second cook finds the links of the first, to a folder that went
# the data root of the cooks: the game, the packages of the chapter, and those that all chapters share
ln -s $C/game $X/game; for f in $G/plain/*.upk $S/audio-plain/*.upk; do [ -e $X/plain/${f##*/} ] || ln -s $f $X/plain/; done
screen_films $X/plain/*.upk
echo inputs-ok zones $zones live $live
VOICES=$(languages voices "$C/game")
ZONE_OPTIONS="--chapters $T --mirrors --water-layers" BANK_OPTIONS="--chapters $T"
for l in $VOICES; do room; ( streamed_bank $ID "$X" $F/audio $l ) & job audio-$l.log; done
streamed_zones $ID "$X" "$G" $ALL
gather
# The live sets come after the zones: a level that comes later in play can be in no zone, like the one where Ropeburn is on the phone in chapter 3.
E=($G/$CHAPTER/E0); for z in ${ALL#E0}; do E+=($(zone_dir $z)/$CHAPTER/$z); done
mkdir -p $F/characters; B=$BASE/stage/legacy  # Faith, the enemies and the weapons come from the first maps of the game, for every chapter
{ people --sp01 "$B" "$B/sp01_z0" $F/characters; streamed_cast "$X" $F/characters Z "${E[@]}"; people --marks "$X" $F/characters "${E[@]}"; } >characters.log 2>&1; echo characters-ok
people --crowd "$X" $F/characters "${E[@]}" >pedestrians.log 2>&1; echo pedestrians-ok
languages card "$C/game" $S/card --captions "$L/me_cook_captions" --voices $F/audio >languages.log 2>&1
python3 "$RECIPE/signed.py" note "$H" "$S" cook.started
