# What cook.sh (the chapters of the release) and cook-chapter.sh (a package of one chapter) do in the same way.
# Read after env.sh.
# The game data comes from a copy on the Linux disk. The Windows share needs a free block of 64 KB for each
# read, and a read fails (then "bad VTX1 mip entry") when the memory of WSL is in small pieces.
C=$COOK_DATA; mkdir -p $C/game/TdGame
rsync -a --exclude Movies $D/game/ $C/game/; rsync -a $D/sp00-vtex $D/plain $C/
room() { while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-4}" ]; do sleep 1; done; }
# Each cook in the background is a job with its logs, in their order. gather waits for all of them and names the ones that failed,
# with the end of the log that such a job wrote last.
pids=(); declare -A logs
job() { pids+=($!); logs[$!]=$*; }
gather() { local p log rc=0; for p in "${pids[@]}"; do wait "$p" && continue; rc=1
  log=$(ls -t ${logs[$p]} 2>/dev/null | head -n 1 || true); echo "failed: ${log:-${logs[$p]}}"; [ -z "$log" ] || tail -n 3 "$log"; done
 pids=(); return $rc; }
# the languages of the card (env.sh). The converter of a player takes the one of the PC game when none is asked for
# (me_languages.py choose)
languages() { python3 "$SRC/tools/me_languages.py" "$@" --languages "$LANGUAGES"; }
# streamed_zones CHAPTER DATA GRAPH ZONE...: packages, collision and scene of each zone folder of a chapter whose levels come and go one by
# one. The first zone cooks in GRAPH. Each other one cooks in its own directory, because the cooks write their light planes there.
# The cooker adds a scene for a live set only when it brings a picture missing from the earlier scenes.
# ZONE_OPTIONS: more options of the cook, such as --chapters TABLE.
# SCENE_OPTIONS: the same from the configuration ("env"), for every scene of the package: --srgb-textures, --diffuse-budget PLAN.
# SCREENS: the folder of screen_films, the pictures of the films that televisions and computers show (docs/engine/rule-films-on-surfaces.md).
# screen_films PACKAGE...: the films of these packages come from the player's data and do not depend on the commit, so those that
# SCREENS=<folder that me_screen_frames.py made> or the data root holds are linked. ffmpeg makes only the others, and without it the cook
# stops here, not after its zones.
screen_films() { local f from=${SCREENS:-$D/screens}; SCREENS=$S/screens; rm -rf "$SCREENS"; mkdir "$SCREENS"
 for f in "$from"/*.frames; do [ ! -e "$f" ] || ln -s "$f" "$SCREENS/"; done
 python3 "$SRC/tools/me_screen_frames.py" "$SCREENS" "$@" --ffmpeg "${FFMPEG:-ffmpeg}" >screens.log 2>&1 || { tail -2 screens.log; exit 1; }
 echo screens-ok; }
zone_dir() { [[ $1 == E* ]] && echo $S/zone${1#E} || echo $S/zone-$1; }  # E3: zone3, L3: zone-L3
streamed_zone() {
 $L/me_sp01_cook "$2" "$3" --chapter $1 $ZONE_OPTIONS ${SCENE_OPTIONS:-} --set $4 --shared-textures --streamed --only boot,collision,scene ${SCREENS:+--screens "$SCREENS"} >$S/zone${4#E}.log 2>&1; echo zone${4#E}-ok; }
streamed_zones() { local id=$1 data=$2 graph=$3 first=$4 z d; shift 4
 room; streamed_zone $id "$data" "$graph" $first & job $S/zone${first#E}.log
 gather
 for z in "$@"; do d=$(zone_dir $z); mkdir $d; ln -s $graph/plain $d/plain; cp -al $graph/texture-views $d/; done
 for z in "$@"; do room; streamed_zone $id "$data" "$(zone_dir $z)" $z & job $S/zone${z#E}.log; done; }
# streamed_bank CHAPTER DATA OUT LANGUAGE: the voices and sounds of a chapter, with the plan of each zone. BANK_OPTIONS: as above
streamed_bank() { local made=$S/audio-$4; rm -rf $3/$4 $made
 $H/me_cook_audio "$2" "$made" --plain "$S/audio-plain" --loc "$S/audio-plain" --chapter $1 $BANK_OPTIONS --sets all --format vap --lang $4 >$S/audio-$4.log 2>&1
 mkdir -p $3; mv $made/$4 $3/$4; echo audio-$4-ok; }
people() { $L/me_cook_characters "$@"; }
# streamed_cast DATA OUT TAG FOLDER...: the enemies and the people of the cut scenes of each zone folder. The report of zone n is cast-TAGn.tsv.
streamed_cast() { local data=$1 out=$2 tag=$3 n=0 z; shift 3
 for z in "$@"; do people --bots "$data" $z $out; people --cast "$data" $z $out; mv $out/cast.tsv $out/cast-$tag$n.tsv; n=$((n+1)); done
 people --cast-list $out
 for z in "$@"; do people --check-weapons "$data" $z $out; done; }
ZONE_OPTIONS= BANK_OPTIONS=
