source "$RECIPE/env.sh"
F=$OUT/sp01b; U=$S/lzo/amr_unit_tests; R=$WORK/route; mkdir -p $R
"$H/me_stream_pack" --check "$F/levels.vlp" --stage SP01b "$F" --cap 83886080
[ "$(wc -l < "$F/E0/stream-ahead.txt")" -ge 3 ]; tr -d "\r" < "$SRC/tools/routes/flight.stream-ahead.txt" | cmp - "$F/E0/stream-ahead.txt"; head -1 "$F/E0/stream-ahead.txt" | cmp - "$F/E0/stream-ahead.first.txt"; ! ls $F/E[1-8]/stream-ahead.txt 2>/dev/null; ! ls $F/E*/alc3.strict 2>/dev/null; [ ! -e $OUT/zones.flag ]
(
for c in level_resident_sliced level_resident_boot_uses level_stream_gate frame_probe_ unload_keys_detaches route_ async_package_; do ME_SP01_DATA="$T" ME_SP01_STAGE="$T/sp01_z0" timeout 1500 "$U" --no-skip "$c" || exit 1; done
export AMR_STREAM_UNITS=8192 ME_GC=check ME_SP01_DATA="$T" ME_CAMPAIGN_PLAIN="$S/audio-plain" ME_LEVEL_PACK="$F/levels.vlp" ME_FLIGHT_STAGE="$F" ME_FLIGHT_AUDIO_BANKS="$F/audio" ME_CAST_CHARACTERS="$F/characters" ME_MATERIAL_FLIGHT="$F"
for c in level_resident_requires_matching_zone_digests flight_display_predicts me_flight_story_streams_each_zone_from_the_one_before me_flight_block_while_loading_holds_the_world_in_slices me_flight_death_keeps_an_exchange_in_slices me_flight_respawn_waits_for_the_levels_of_its_checkpoint me_flight_restart_does_not_bring_back_a_departing_script_level me_flight_death_before_the_preparation_is_ready me_flight_death_after_the_preparation_is_ready me_flight_restart_before_the_preparation_is_ready me_flight_restart_after_the_preparation_is_ready me_campaign_held_flush_uses_prepared_level_immediately; do timeout 1500 "$U" --no-skip "$c" || exit 1; done
) > $WORK/cases.log 2>&1 & u=$!
export AMR_STREAM_UNITS=8192 ME_GC=indexed AMR_TRACE_ARRIVALS=1 ME_STREAM_WATCH="$SRC/tools/routes/flight.watch" ME_SP01_DATA="$T" ME_LEVEL_PACK="$F/levels.vlp" ME_FLIGHT_STAGE="$F" ME_FLIGHT_AUDIO_BANKS="$F/audio" ME_CAST_CHARACTERS="$F/characters" ME_MATERIAL_FLIGHT="$F"
rc=0; "$H/me_auto_player" "$T" "$F" "$OUT/flight.route" $R/flight.tsv > $R/stdout.txt 2> $R/route.log || rc=$?
echo "route exit $rc: $(tail -1 $R/flight.tsv | cut -f1-13)"
python3 "$SRC/tools/flight_check.py" "$OUT/flight.route" $R/flight.tsv
[ $rc = 0 ] && tail -1 $R/flight.tsv | cut -f4 | grep -qx Plaza
grep -a "^stream ahead" $R/route.log; echo "owner reads: $(grep -a '^stream owner ' $R/route.log | grep -avc 'reads=0 bytes=0') of $(grep -ac '^stream owner ' $R/route.log)"
! grep -a "^stream owner f[0-9]* [^ ]* arrival" $R/route.log | grep -av "reads=0 bytes=0"; ! grep -a "^stream collision .* slow" $R/route.log
echo "level waits: $(grep -ac 'level wait begins' $R/route.log $R/stdout.txt | tr '\n' ' ')"
wait $u || { tail -30 $WORK/cases.log; exit 1; }; grep -aE "^[0-9]+ cases" $WORK/cases.log
# The loose cook remains available for the other release checks.
if [[ -n ${ME_MEPAK_OUT:-} ]]; then
    bash "$RECIPE/mepak.sh" "$H" "$F" "$ME_MEPAK_OUT/${F##*/}"
fi
