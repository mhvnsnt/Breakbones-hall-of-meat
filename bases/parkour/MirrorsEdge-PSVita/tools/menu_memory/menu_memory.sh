#!/bin/bash
# The memory that is left on the console in each part of Flight, with the real menus: one play of the whole route.
#   bash menu_memory.sh WORK [OUT]
# WORK: work folder of the package (host/, src/, stage/, vita/, as release.py leaves them). It is read, never written.
# OUT: where the results go (default ~/me-gates/ml/<name of WORK>).
# PLAYER=<program>  rehearsal only: another me_auto_player than the one of the package. The output says so.
# Exit 0: at least 8 MB are left in every part (COMPUTED), table OUT/table.tsv. Exit 1: RED, with the reason.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(readlink -f "${1:?usage: menu_memory.sh WORK [OUT]}") || exit 1
out=${2:-$HOME/me-gates/ml/$(basename "$work")}
data=$work/stage/legacy; flight=$work/stage/out/sp01b; menus=$work/stage/out/menus; route=$work/stage/out/flight.route
player=${PLAYER:-$work/host/me_auto_player}
red() { echo "RED: $*"; exit 1; }
[ -x "$player" ] || red "no program $player"
[ -f "$menus/TdMainMenu.upk" ] || red "no menus in $menus: the package was cooked without them"
[ -f "$flight/levels.vlp" ] || red "no $flight/levels.vlp: the stage is not complete"
[ -f "$route" ] || red "no $route: the package has no route"
case $(readlink -m "$out")/ in "$work"/*) red "OUT lies inside the package";; esac
mkdir -p "$out/run" && rm -f "$out"/run/on.* "$out/table.tsv" || exit 1
stops=${STOPS:-60,450,1000,1700,2000,2200,2600,4200,6300,6600,7500,8100,8400,8900,9500,10700,11200,12000,12400,13300,13440,13800,14500,15200,15650,15900,16200,16500}
play() (
  cd "$out" || exit 1
  export ME_GC=indexed AMR_STREAM_UNITS=8192 ME_SP01_DATA=$data ME_LEVEL_PACK=$flight/levels.vlp ME_FLIGHT_STAGE=$flight
  export ME_FLIGHT_AUDIO_BANKS=$flight/audio ME_CAST_CHARACTERS=$flight/characters ME_MATERIAL_FLIGHT=$flight ME_ROUTE_MENUS=$menus
  export ME_STREAM_WATCH=$work/src/tools/routes/flight.watch  # without it the lift of the Office does not open
  export ME_ROUTE_HEAP=1 ME_ROUTE_PAUSE_REFUSED=1 ME_ROUTE_PAUSE=$stops,999999  # the last one is after the end: the route is played whole
  nice -n 19 "$player" "$data" "$flight" "$route" run/on.tsv >run/on.out 2>run/on.err
  echo $? >run/on.exit
)
# The package is mounted read-only in a space of its own, so nothing that the play does can change what goes on the card.
export -f play; export out data flight menus route stops work player
unshare -rm bash -c 'mount --bind "$work" "$work" && mount -o remount,ro,bind "$work" && ! touch "$work/.x" 2>/dev/null && play'
[ -z "${PLAYER:-}" ] || echo "REHEARSAL: played by $PLAYER, not by the program of the package"
static=$(python3 -B "$here/static_growth.py" "$work/vita/eboot.bin") || red "no program in $work/vita: its static memory is not known"
heap=$(grep -o 'AMR_VITA_HEAP_MIB=[0-9]*' "$work/src/tools/deploy/recipes/build.sh" | head -n 1 | cut -d= -f2)
[ -n "$heap" ] || red "no heap size in the recipe of the package"
python3 -B "$here/menu_table.py" "$out/run" "$stops" "$out/table.tsv" "$heap" "$static" "$here/reference.tsv" || exit 1
# Video memory: the levels of Flight with HUD and cast (estimate of the pack tool), then the dearest page of the menus on top.
free=$("$work/host/me_stream_pack" --check "$flight/levels.vlp" --stage SP01b "$flight" --cap 83886080 | sed -n 's/^cdram .*largest_free=//p')
[ -n "$free" ] || red "no figure for the video memory of $flight/levels.vlp"
page=1048576  # MEASURED on the host: objectives 1 MB, pause and options 512 KB (docs/engine/platform-interface-drawing.md)
echo "VIDEO MEMORY, COMPUTED: $free bytes free in Flight, $((free - 524288)) with the pause, $((free - page)) with the objectives open"
[ $((free - page)) -ge 1048576 ] || red "less than 1 MB of video memory left with the objectives open"
