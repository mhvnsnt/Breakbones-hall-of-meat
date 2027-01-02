# Every planned case of every test program, alone in its process, with the files of this release and --no-skip.
# This step only runs them. gate.py judges the outputs against expected.tsv, which was written before the build.
source $RECIPE/env.sh
# The Edge gets the characters and the sound banks of this release. A link that an earlier stage left to its own bank goes.
for l in sp01_z0/scene/characters sp01_z0/audio sp01_z2/audio; do [ ! -L $T/$l ] || rm $T/$l; ln -sT $O/$l $T/$l; done
mkdir -p $WORK/char-root $WORK/campaign-root; ln -sfn $CAMPAIGN_PLAIN $WORK/campaign-root/plain; ln -sfn $T/game $WORK/campaign-root/game
ln -sf $O/sp00/characters/* $WORK/char-root/; [ -e $O/sp00/characters/celeste-stand.van ] || ln -sfn $O/sp01b/characters/celeste-stand.van $WORK/char-root/
# The packages of the riot shield alone, and the folder where the Kismet, music and damage cases write their files for the PC bench.
mkdir -p $WORK/riot $WORK/kismet/order
ln -sf $COOK_DATA/game/TdGame/CookedPC/Characters/{AT_Cop,CH_TKY_Cop_Riot}.upk $COOK_DATA/game/TdGame/CookedPC/Weapons/WP_RiotShield.upk $CAMPAIGN_PLAIN/{Core,Engine,GameFramework,TdGame,Tp,Ts}.upk $WORK/riot/
rm -rf $S/ui; $S/lzo/me_cook_ui $D $S/ui > ui.log 2>&1 || { cat ui.log; exit 1; }
export D  # me_skel_pc_sp00 reads this very name
# Every package of the campaign, for the cases that ask for a level of another chapter, under those of Flight with their voices.
rm -rf $WORK/campaign-plain; mkdir $WORK/campaign-plain; ln -s $CAMPAIGN_PLAIN/* $WORK/campaign-plain/; ln -sf $S/audio-plain/* $WORK/campaign-plain/
ln -sf $O/menus/TdMainMenu{,_Audio0}.upk $WORK/campaign-plain/  # the title has the only music tracks that a level changes
export ME_SP01_DATA=$T ME_SP01_STAGE=$T/sp01_z0 ME_SP00_DATA=$T/sp00 ME_SP00_ALC=$O/sp00/collision ME_DATA_ROOT=$T/sp00 ME_SCENE_DIR=$O/sp00 ME_SP01_SCENE_ROOT=$O
export ME_FLIGHT_STAGE=$O/sp01b ME_FLIGHT_AUDIO_BANKS=$O/sp01b/audio ME_CAST_CHARACTERS=$O/sp01b/characters ME_MATERIAL_FLIGHT=$O/sp01b ME_LADDER_FLIGHT=$O/sp01b
# Every kind of guard at one checkpoint of the Flight: each is drawn, and each fights. In ME_STORY_STAGE only
# chapters 2, 6 and 9 have bodies, for one case each.
export ME_GUARDS_STAGE=$O/sp01b ME_STORY_GUARDS="SP01b Avenue"
export ME_LEVEL_PACK=$O/sp01b/levels.vlp ME_LEVEL_CHUNKS=$S/chunks ME_CAMPAIGN_PLAIN=$WORK/campaign-plain ME_CAPTION_BANKS=$S/captions ME_CAPTION_COOK_LOC=$S/audio-plain ME_UI_STAGE=$S/ui ME_UI_PACK=$S/ui/me_ui.pak ME_ROUTE_MENUS=$O/menus
export ME_SIM_PERF_REPLAY=1 ME_SIM_PERF_PACK=$T/sp00 ME_SIM_PERF_ALC=$O/sp00/collision ME_CHARACTER_DIR=$WORK/char-root ME_AUDIO_DATA_ROOT=$T/sp00 ME_AUDIO_BANKS=$O/audio
export ME_PLAZA_PLAIN=$CAMPAIGN_PLAIN ME_MATERIAL_PLAIN=$CAMPAIGN_PLAIN ME_MATERIAL_CAMPAIGN_PLAIN=$CAMPAIGN_PLAIN ME_CAMPAIGN_DATA_ROOT=$WORK/campaign-root
export ME_TRANSFER_DATA=$D ME_TRANSFER_EDGE=$T/sp01_z0/plain ME_TRANSFER_ESCAPE=$S/audio-plain ME_SWEEP_RECORDINGS=$D/reports/gates/sweeps/full_1
export ME_FILMS=$O/films ME_GAME=$COOK_DATA/game ME_CROWD_CHARACTERS=$O/sp01b/characters
# The other game of this engine: its cases guard code that both games run.
export AMR_PACKAGE_DIR=$OTHER_GAME/packages AMR_PARTICLE_DATA_DIR=$OTHER_GAME/packages AMR_TEXTURE_DIR=$OTHER_GAME/CookedXenon AMR_NAV_PACKAGE_DIR=$OTHER_GAME/packages AMR_W1_FIGHT_PACKAGES=$OTHER_GAME/packages AMR_W1_COALESCED=$OTHER_GAME/CookedXenon/Coalesced_INT.bin
# The combat tape was recorded on the cooked collision of each level: on the global one it meets nobody.
rm -rf $WORK/other-alc; mkdir -p $WORK/other-alc
$H/amr_world $OTHER_GAME/packages --coalesced $OTHER_GAME/CookedXenon/Coalesced_INT.bin --level Chapter1_W1_P --start w1_blade_approach --collision-source cooked_flags \
  --ticks 240 --cook-level-collision $WORK/other-alc --level-collision 2 --no-collision-cache > other-alc.log 2>&1 || { tail other-alc.log; exit 1; }
export AMR_W1_COOKED_COLLISION_CACHE=$WORK/other-alc
nice python3 -B $RECIPE/cases.py $WORK/expected.tsv $WORK $S/lzo $H
