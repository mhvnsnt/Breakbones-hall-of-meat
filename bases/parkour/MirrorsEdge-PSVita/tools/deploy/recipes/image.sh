# the cooked scenes against the captures of the PC game; the exceptions are known debt
# with the colour curve that the PC game has at each camera, read from the packages of the zone
# every camera list of the game file, one report each: gate.py wants each camera of each list
source $RECIPE/env.sh; I=$SRC/tools/image_check; rc=0; rm -f $WORK/image*.tsv
for n in flight_office flight_end; do
 $H/me_image_check --scenes $O/sp01b --captures $D/pc-oracle/captures/$n --cameras $I/$n.tsv --exceptions $I/${n}_exceptions.tsv \
  --data $T --plain $O/sp01b --chapter SP01b --report $WORK/image-$n.tsv || rc=1
done; exit $rc
