# once: the cook inputs of a package of one chapter that no step of the recipe makes
mkdir -p $WORK/stage; cd $WORK/stage; [ -f ready ] && exit 0
rsync -a $STAGE_KIT/audio-plain ./
touch ready
