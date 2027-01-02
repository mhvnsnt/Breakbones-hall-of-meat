# once: the cook inputs that no step of the recipe makes, copied from an earlier stage
mkdir -p $WORK/stage; cd $WORK/stage; [ -f ready ] && exit 0
for d in legacy graph game audio-plain; do rsync -a $STAGE_KIT/$d ./; done
mkdir -p captions; ln -sfn $OUT/audio captions/sp00; ln -sfn $OUT/sp01_z0/audio captions/edge; ln -sfn $OUT/sp01b/audio captions/flight
rm -f legacy/t.bak legacy/sp01_z0/scene/characters legacy/sp01_z2/audio
touch ready
