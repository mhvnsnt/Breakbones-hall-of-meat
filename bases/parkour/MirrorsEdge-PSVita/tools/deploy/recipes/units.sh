# Every case in one process, without game data. A case that skips here must pass in cases.sh: gate.py joins the two
# by name, so this step only asks that the run reaches its end. --no-skip makes each skip a named failure.
source $RECIPE/env.sh; cd $H; env -i HOME=$HOME PATH=$PATH ./amr_unit_tests --no-skip > $WORK/units.txt 2>&1 || true
tail -1 $WORK/units.txt | tee /dev/stderr | grep -qE "^[0-9]+ cases, "
