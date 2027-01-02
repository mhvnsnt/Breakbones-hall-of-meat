# what the program can show is in the package: films, menus, voices, pedestrians. Then the objects of a scene:
# the cast is the one of this cook: the report beside the staged characters, no other folder
source $RECIPE/env.sh; cd $SRC/tools/presence_check; rc=0
python3 $RECIPE/complete.py $SRC $O $D/game $(python3 $SRC/tools/me_languages.py voices $D/game --languages "$LANGUAGES") || rc=1
python3 $RECIPE/signed.py check $H $S $O || rc=1
# everything that a factory of the chapter can make has its mesh, and so has every loose actor of the physics
# (every package of the campaign, with those of Flight, as in cases.sh: COOK_DATA/plain can hold the shared ones only)
rm -rf $S/loose-plain; mkdir $S/loose-plain; ln -s $CAMPAIGN_PLAIN/*.upk $S/loose-plain/; ln -sf $S/audio-plain/*.upk $S/loose-plain/
python3 $SRC/tools/me_chapter_table.py $D/game/TdGame/CookedPC/Maps --table $S/loose-table.tsv >/dev/null || rc=1
python3 loose_meshes.py $S/loose-plain $S/loose-table.tsv SP01b $O/sp01b/characters || rc=1
python3 presence_check.py --pc $D/pc-oracle/captures/presence/office.drawn.tsv --exceptions flight_office_exceptions.tsv --scene $O/sp01b/E2/scene $O/sp01b/E3/scene --characters $O/sp01b/characters || rc=1
exit $rc
