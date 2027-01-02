#!/usr/bin/env bash
# The order of the level sequences, one command: all.sh AMR_UNIT_TESTS WORK_FOLDER [PYTHON]
# 1. 1220 random graphs in twelve kinds: ours writes them, the PC program runs them, graphs.py compares.
# 2. The radial damage in three maps with few actors: radial.py compares it the same way.
#    Then the music of two maps: random orders to their actions, and the volume of every track in each tick (music.py).
# 3. The real sequences of the maps of chapters 0 and 1, run by both: the links, delays, numbers and Matinee lengths of the
#    packages. Actions that the bench does not have are replaced on both sides (Graphs::real says how).
# 4. The same maps with all their own actions, in ours only: each event alone, then all at once. The order of the actions is compared with
#    ORDER_REFERENCE (one "sha256 map" line for each map; without it the file WORK/maps.sha256 is written and the step is red).
# Needs ME_SP01_DATA, ME_CAMPAIGN_PLAIN, PC_BENCH_EXE, PC_BENCH_CLASSES, and KISMET_BENCH_PC as in graphs.py.
set -u
bin=$1 work=$2 python=${3:-python3} here=$(cd "$(dirname "$0")" && pwd) red=0
mkdir -p "$work/graphs" "$work/order" "$work/real"
export ME_SP01_DATA ME_CAMPAIGN_PLAIN

graphs() {  # SEED COUNT KIND
    local file="$work/graphs/$1.txt"
    ME_KISMET_GRAPHS="$file,$1,$2${3:+,$3}" "$bin" --no-skip me_kismet_graphs_for_the_pc_bench > "$file.log" 2>&1 &&
        "$python" -B "$here/graphs.py" "$file" > "$file.result" 2>&1
    local rc=$?
    cat "$file.result"
    return $rc
}
graphs 1 60 flat,start,once & a=$!
graphs 2 60 flat,start & b=$!
wait $a || red=1; wait $b || red=1
graphs 3 60 start,once & a=$!
graphs 4 60 start & b=$!
wait $a || red=1; wait $b || red=1
graphs 5 60 once & a=$!
graphs 6 120 start,once,more & b=$!
wait $a || red=1; wait $b || red=1
graphs 7 120 start,once,chance & a=$!
graphs 8 120 start,once,more,chance & b=$!
wait $a || red=1; wait $b || red=1
graphs 9 160 start,once,scene & a=$!
graphs 10 160 start,scene,more,chance & b=$!
wait $a || red=1; wait $b || red=1
graphs 11 160 start,once,scene,linked & a=$!
graphs 12 80 start,scene,more,chance,linked & b=$!
wait $a || red=1; wait $b || red=1

for map in Tutorial_p Edge_Pt2_Spt Escape_Off-R1_Spt; do
    file=$work/graphs/radial.$map.txt
    ME_KISMET_MAPS=$map ME_RADIAL="$file,1,400" "$bin" --no-skip me_radial_damage_for_the_pc_bench > "$file.log" 2>&1 &&
        "$python" -B "$here/radial.py" "$file" || red=1
done

for seed in 1 2 3; do
    file=$work/graphs/music.$seed.txt
    ME_MUSIC="$file,$seed,3000" "$bin" --no-skip me_music_tracks_for_the_pc_bench > "$file.log" 2>&1 &&
        "$python" -B "$here/music.py" "$file" || red=1
done

for seed in 1 2 3; do  # the title: ME_CAMPAIGN_PLAIN needs TdMainMenu and TdMainMenu_Audio0
    file=$work/graphs/set_music.$seed.txt
    ME_SET_MUSIC="$file,$seed,4000" "$bin" --no-skip me_set_music_track_for_the_pc_bench > "$file.log" 2>&1 &&
        "$python" -B "$here/set_music.py" "$file" || red=1
done

maps() { ls "$ME_CAMPAIGN_PLAIN" | sed 's/\.upk$//' | grep -E '^(Tutorial|Edge|Escape)_' | sort -u | awk "NR % 2 == $1"; }
real() {  # part 0 or 1 of the maps
    maps $1 | {
        rc=0
        while read -r map; do
            file=$work/real/$map.txt
            ME_KISMET_MAPS=$map ME_KISMET_REAL=$file "$bin" --no-skip me_kismet_real_maps_for_the_pc_bench > "$file.log" 2>&1 &&
                "$python" -B "$here/graphs.py" "$file" > "$file.result" 2>&1 || { rc=1; echo "$map differs, or did not run"; }
            grep -h 'graphs,' "$file.result"
        done
        exit $rc
    }
}
real 0 & a=$!
real 1 & b=$!
wait $a || red=1; wait $b || red=1

order() {  # part 0 or 1 of the maps
    maps $1 |
        while read -r map; do
            ME_KISMET_MAPS=$map ME_KISMET_ORDER="$work/order" "$bin" --no-skip me_kismet_order_of_real_maps > "$work/order/$map.log" 2>&1 ||
                echo "$map did not run"
        done
}
rm -f "$work"/order/*.txt
order 0 & order 1 & wait
(cd "$work/order" && for f in *.txt; do
    if command -v sha256sum > /dev/null; then sha256sum < "$f"; else shasum -a 256 < "$f"; fi | sed "s/ .*/ ${f%.txt}/"
done) > "$work/maps.sha256"
if [ -f "${ORDER_REFERENCE:-}" ]; then
    diff "$ORDER_REFERENCE" "$work/maps.sha256" > "$work/maps.diff" && echo "maps: $(wc -l < "$work/maps.sha256") as the reference" ||
        { red=1; echo "maps that differ: $(sed -n 's/^[<>] [0-9a-f]* //p' "$work/maps.diff" | sort -u | tr '\n' ' ')"; }
else
    red=1; echo "maps: no ORDER_REFERENCE, $work/maps.sha256 written"
fi
exit $red
