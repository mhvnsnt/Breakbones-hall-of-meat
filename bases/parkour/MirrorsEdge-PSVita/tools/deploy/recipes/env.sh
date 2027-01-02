# Folders of the release recipe. release.py gives WORK, SRC, OUT, COMMIT and REPO, and one variable for each
# folder that the configuration declares outside the work folder (docs/DEPLOYMENT.md). No script names a path itself.
set -euo pipefail
export PYTHONUTF8=1 PYTHONIOENCODING=utf-8 PYTHONDONTWRITEBYTECODE=1
ulimit -c 0
S=$WORK/stage; H=$WORK/host; V=$WORK/vita; D=$DATA_ROOT
T=$S/legacy; O=$S/out; G=$S/graph
LANGUAGES=${LANGUAGES:-FRA INT}  # of the card, the first one first
export LD_LIBRARY_PATH=$D/deps/usr/lib/x86_64-linux-gnu TMPDIR=$S
cd $S
