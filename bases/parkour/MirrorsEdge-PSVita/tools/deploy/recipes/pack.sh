source $RECIPE/env.sh; F=$O/sp01b
python3 "$RECIPE/merge.py" $F $G/sp01b $S/zone[1-8]/sp01b
: > packs.log
for zones in '0 2' '3 4' '5 6' '7 8'; do set -- $zones; $H/me_pack_textures --shared "$F/textures" "$F/E$1/scene/Escape_p.vsc" "$F/E$2/scene/Escape_p.vsc" >>packs.log 2>&1; done
$H/me_pack_textures --shared "$F/textures" "$F/E1/scene/Escape_p.vsc" >>packs.log 2>&1
cp $V/eboot.bin $V/me_vita.vpk $O/
python3 -B "$RECIPE/relink.py" --tests > relink-tests.log 2>&1 || { tail -20 relink-tests.log; exit 1; }
