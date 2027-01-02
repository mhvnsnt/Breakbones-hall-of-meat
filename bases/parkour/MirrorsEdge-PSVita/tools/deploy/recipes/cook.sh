# Everything that the package holds, from the game data and the tools of this commit. Nothing is copied from an earlier
# release: only FILMS comes ready, because the films do not depend on the commit. complete.py checks the result.
source $RECIPE/env.sh; source $RECIPE/streamed.sh; L=$S/lzo
# The surfaces whose pattern stands apart (docs/engine/rule-pattern-apart.md), computed from a route. A list that is missing or
# names no surface stops the cook here, before any work: a cook without it blurs those floors. ME_NO_PATTERNS=1 asks for that.
ln -sfn "$D/patterns" patterns; [ "${ME_NO_PATTERNS:-}" = 1 ] || for l in edge flight; do grep -qs '^[^#]' patterns/$l.tsv ||
 { echo "no patterns/$l.tsv in $D, or no surface in it (ME_NO_PATTERNS=1: cook without the lists)"; exit 1; }; done
pattern() { [ "${ME_NO_PATTERNS:-}" = 1 ] || echo "--patterns $S/patterns/$1.tsv"; }
# the cook walks these folders too: through the Windows share the walk fails ("cannot increment recursive directory iterator")
for l in game legacy/game legacy/sp00/game; do ln -sfn $C/game/TdGame/CookedPC $l/TdGame/CookedPC; done
rm -rf out lzo tutorial zone? graph/sp01b legacy/sp01_z0/{zone0,zone2,scene,alc3.sources} legacy/sp01_z2 legacy/alc00.sources; find legacy -name "*.amb" -delete
python3 "$RECIPE/relink.py" > relink.log 2>&1
test ! -e $O; mkdir -p $O/{plain,sp01_z0/plain,sp00,sp01_z2,sp01b}
mkdir -p $O/{audio,sp01_z0/audio,sp01_z2/audio,sp01b/audio,sp00/characters,sp01_z0/scene/characters,sp01b/characters}
for z in sp00 sp01_z0; do p=$T/$z/plain
 $H/amr_body_cook --packages "$p" --out "$p" --pack-id "$(cat "$p/me-boot.id")" >body-$z.log 2>&1
 out=$O/plain; [[ $z == sp01_z0 ]] && out=$O/sp01_z0/plain
 cp "$p"/*.amb "$p/me-boot.id" "$out/"; cp -al "$p"/*.upk "$out/"; done
# Edge bodies (AMB1) carry the core revision: one per package, made by this cook, or the release stops
for p in $O/plain $O/sp01_z0/plain; do u=$(ls $p/*.upk | wc -l); a=$(find $p -name "*.amb" -newer relink.log | wc -l); [ $a = $u ] || { echo "AMB1: $a blobs for $u packages in $p"; exit 1; }; done
echo bodies-ok
VOICES=$(languages voices "$C/game"); LETTERS=$(languages letters "$C/game")
# the films of the story (docs/engine/rule-films-over-the-screen.md): 150 MB for one language. They do not depend on the commit:
# FILMS=<folder that me_cook_films.py made>; COOK_FILMS=<TdGame/Movies of the player> makes them here, with ffmpeg and ffprobe
if [ -n "${COOK_FILMS:-}" ]; then FILMS=$S/films
 python3 "$SRC/tools/me_cook_films.py" "$COOK_FILMS" "$FILMS" $VOICES --ffmpeg "${FFMPEG:-ffmpeg}" --ffprobe "${FFPROBE:-ffprobe}" >films.log 2>&1 || { tail -2 films.log; exit 1; }; fi
[ -n "${FILMS:-}" ] && [ -f "$FILMS/films.tsv" ] || { echo "no films: name FILMS or COOK_FILMS"; exit 1; }
cp -a "$FILMS" $O/films; echo films-ok
# the small films of the loads once more, for a thread that draws them without the GPU (docs/engine/rule-films-while-loading.md)
for f in $O/films/loading*.mp4; do n=$(basename "$f" .mp4)
 "${FFMPEG:-ffmpeg}" -v error -i "$f" -f rawvideo -pix_fmt rgb24 - | $H/me_cook_loading_film 960 544 30 $n $O/films/$n.film >>loading-films.log 2>&1 ||
  { tail -2 loading-films.log; exit 1; }; done; echo loading-films-ok
screen_films "$T"/plain/*.upk
# the bank of Flight has the plans of each zone
for l in $VOICES; do room; ( streamed_bank sp01b "$C" $O/sp01b/audio $l ) & job audio-$l.log; done
 # The bank of the tutorial has the plan of its one zone.
 for l in $VOICES; do room; rm -rf $O/audio/$l tutorial-audio-$l
 ( $H/me_cook_audio "$T/sp00" "$S/tutorial-audio-$l" --loc "$S/audio-plain" --format vap --lang $l >tutorial-audio-$l.log 2>&1
   mkdir -p $O/audio; mv tutorial-audio-$l/$l $O/audio/$l; echo tutorial-audio-$l-ok ) & job tutorial-audio-$l.log; done
 # The two banks of the Edge have their plans from the same cook.
 for z in 0 2; do for l in $VOICES; do room; rm -rf $O/sp01_z$z/audio/$l edge-audio-$z-$l
 ( $H/me_cook_audio "$T" "$S/edge-audio-$z-$l" --levels "$T/sp01_z0/zone$z.levels" --loc "$T/loc" --format vap --lang $l >edge-audio-$z-$l.log 2>&1
   mkdir -p $O/sp01_z$z/audio; mv edge-audio-$z-$l/$l $O/sp01_z$z/audio/$l; echo edge-audio-$z-$l-ok ) & job edge-audio-$z-$l.log; done; done
# the pictures of the menus, from the player's packages of the interface; the scenes and their scripts are read as they are
room; ( rm -rf menus; mkdir menus; python3 "$SRC/tools/me_unpack.py" -o "$S/menus" $(ls $C/game/TdGame/CookedPC/{UI/*,EngineFonts,EngineResources}.upk | grep -vE "_(CHS|CHT|CZE|HUN|JPN|KOR|POL|RUS)") $C/game/TdGame/CookedPC/{IpDrv,Fp,TdMenuContent}.u \
    $(for l in $LETTERS; do echo "$C/game/TdGame/CookedPC/UI/UI_Fonts_Final_$l.upk"; done)
  for f in $C/plain/*.upk; do [ -e menus/${f##*/} ] || ln -s $f menus/; done  # last: never written through
  $L/me_cook_menus "$S/menus" "$C/game" "$O/menus.meup" $LETTERS
  # what me_menu_packages and MeTitle open (src/core/me_menus.cpp, me_title.cpp), beside the packages in plain
  python3 "$SRC/tools/me_unpack.py" -o "$S/menus" $C/game/TdGame/CookedPC/Maps/Menu/TdMainMenu{,_Audio*}.me1 "$C/game/TdGame/CookedPC/Audio/A_HUD.upk"; mkdir -p $O/menus
  for n in EngineFonts DefaultUISkin UI_Fonts_Final UI_Skins TdUIResources TdUI TdUI_FrontEnd TdUI_InGame TdUI_InGame_Tutorial TdUI_Options UI_Fonts_PS3 UI_Menus \
    TdUI_FrontEnd_TimeTrial TdUIResources_CheckpointImages TdMenuContent TdMainMenu TdMainMenu_Audio{0..20} A_HUD IpDrv Fp; do cp -L menus/$n.upk $O/menus/; done
  # the songs and the buttons of the menus (docs/engine/rule-sound-of-the-menus.md), one bank for every language: 78 MB
  rm -rf menus-audio; $H/me_cook_audio "$C" "$S/menus-audio" --menus --plain "$S/menus" >menus-audio.log 2>&1 && mv menus-audio/INT $O/menus/audio
  # the floor of the title map, with the samples that spare the console a full read of the packages
  rm -f title.sources; ME_ALC_SEED_OUT=$S/title.sources $H/me_cook_collision title "$C" "$O/menus:$C/plain" "$O/menus" && cp title.sources $O/menus/alc3.sources
  # the city behind the main menu (docs/engine/format-backdrop-map.md), one scene of 14 MB
  mkdir -p city/plain city/light-planes; for f in $C/plain/{Core,Engine,GameFramework,Ts,Tp,TdGame,TdSharedContent,TdSpContent}.upk $S/menus/TdMainMenu.upk; do ln -sfn $f city/plain/; done
  $L/me_sp01_cook "$C" "$S/city" --backdrop TdMainMenu --light 512 --max-diffuse 256 --only scene && mkdir -p $O/menus/city && cp city/tdmainmenu/E0/scene/*.{vsc,vsl,vtex} "$O/menus/city/" || exit 1
  # The texture pack is checked against the loose sources at load time. Keep both.
  "$H/me_pack_textures" "$O/menus/city/TdMainMenu.vsc" || exit 1 ) >menus.log 2>&1 & job menus.log
# the pictures of the particles (docs/engine/format-particle-looks.md), from the packages of the effects
room; ( $L/me_cook_particles "$C/plain" "$C/game" "$O/particles" && mv $O/particles/left.tsv particles-left.tsv ) >particles.log 2>&1 & job particles.log
EDGE=$(pattern edge) ZONE_OPTIONS="$(pattern flight) --mirrors"  # the reflection tables; the other files stay the same
if [[ ${ME_NO_PATTERNS:-} != 1 ]]; then ZONE_OPTIONS+=" --patterns $SRC/tools/routes/flight.billboards.tsv"; fi
streamed_zones sp01b "$T" "$G" E0 E1 E2 E3 E4 E5 E6 E7 E8; ZONE_OPTIONS=
gather
# Edge uses the same common assets as the streamed chapters, but has no VLP cook to write its delta.
"$H/me_stream_pack" --shared-animations "$O"
"$H/me_stream_pack" --edge-animations "$O"
room; ( ME_ALC_SEED_OUT=$T/sp01_z0/alc3.sources $L/me_sp01_cook "$T" "$T" $EDGE ${SCENE_OPTIONS:-} --zone all --max-diffuse 128 --only collision,scene >edge.log 2>&1
  cp -al $T/sp01_z0/{zone0,zone2,alc3.sources,zone*.levels} $O/sp01_z0/; cp -al $T/sp01_z0/scene/. $O/sp01_z0/scene/; cp -al $T/sp01_z2/{scene,zone2.levels} $O/sp01_z2/
  $H/me_pack_textures $O/sp01_z0/scene/Edge_p.vsc $O/sp01_z2/scene/Edge_Pt2.vsc >edgepack.log 2>&1; echo edge-ok ) & job edge.log edgepack.log
room; ( $L/me_cook_scene "$C" "$C/sp00-vtex" "$S/tutorial" >tutorial.log 2>&1
  $H/amr_scene_lod_build $S/tutorial/SP00.vsc $S/tutorial/source-map.csv $S/tutorial/SP00.vsc.vsl >tutorial-lod.log 2>&1
  $H/me_pack_textures $S/tutorial/SP00.vsc >tutorial-pack.log 2>&1
  ME_ALC_SEED_OUT=$T/alc00.sources $H/me_cook_collision "$T/sp00" "$O/sp00/collision" >sp00.log 2>&1
  cp $T/alc00.sources $O/sp00/collision/alc3.sources; cp -al $S/tutorial/. $O/sp00/; echo tutorial-ok ) & job tutorial.log tutorial-lod.log tutorial-pack.log sp00.log
gather
# The characters read the zone folders of this cook. Each folder has one writer at a time, and the order counts: --cast
# cuts two pictures of the tutorial to a quarter, and the plain call writes them whole.
E[0]=$G/sp01b/E0; for n in 1 2 3 4 5 6 7 8; do E[$n]=$S/zone$n/sp01b/E$n; done
room; ( c=$O/sp00/characters; { people --cast "$C" "$T/sp00" $c; mv $c/cast.tsv $c/cast-sp00.tsv; people "$C" $c; people --marks "$C" $c "$T/sp00"; } >characters-tutorial.log 2>&1; echo characters-tutorial-ok ) & job characters-tutorial.log
room; ( c=$O/sp01_z0/scene/characters; { people --sp01 "$T" "$T/sp01_z0" $c; people --cast "$T" "$T/sp01_z0" $c; mv $c/cast.tsv $c/cast-z0.tsv
  people --cast-list $c; people --marks "$T" $c "$T/sp01_z0"; } >characters-edge.log 2>&1; echo characters-edge-ok
  people --crowd "$T" $c "$T/sp01_z0" >pedestrians-edge.log 2>&1; echo pedestrians-edge-ok ) & job characters-edge.log pedestrians-edge.log
room; ( c=$O/sp01b/characters; { people --sp01 "$T" "$T/sp01_z0" $c; streamed_cast "$T" $c F "${E[@]}"
  people --marks "$T" $c "${E[@]}"; } >characters-flight.log 2>&1; echo characters-flight-ok
  people --crowd "$T" $c "${E[@]}" >pedestrians-flight.log 2>&1; echo pedestrians-flight-ok ) & job characters-flight.log pedestrians-flight.log
gather
# the texts, the letters and the captions; the captions stand in every bank, under the English voices where a language has none
banks=(); for d in audio sp01_z0/audio sp01_z2/audio sp01b/audio; do [ ! -d $O/$d ] || banks+=(--voices $O/$d); done
languages card "$C/game" "$O" --fonts "$S/menus" --captions "$L/me_cook_captions" "${banks[@]}" >languages.log 2>&1
# Menu packages are complete only after languages card adds the localized fonts.
# Each search folder has its own identity. Hash relative names in byte order.
for folder in "$O/menus" "$O/menus"/*/; do
  ( export LC_ALL=C; cd "$folder" || exit 1
    set -- *.upk
    [ -f "$1" ] || exit 0
    sha256sum "$@" | sha256sum | awk '{print $1}' > me-boot.id || exit 1
    "$H/amr_body_cook" --packages . --out . --pack-id "$(cat me-boot.id)" || exit 1
  ) >>menus.log 2>&1 || { tail -20 menus.log; exit 1; }
done
# the letters and signs of the HUD, the blood of a hit, and the pictures that an effect of the screen reads as numbers
rm -rf $O/ui; $L/me_cook_ui "$D" "$O/ui" >ui-cook.log 2>&1; echo ui-ok
# last: the collision files of this cook, so that the package takes none of another program
python3 "$RECIPE/signed.py" note "$H" "$S" relink.log
