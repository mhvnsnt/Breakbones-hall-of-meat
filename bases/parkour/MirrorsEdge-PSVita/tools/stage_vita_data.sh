#!/bin/sh
# Stage and preflight the complete AMR Vita data tree.
#
# Usage: tools/stage_vita_data.sh [destination] [tool options...]
#
# Destination defaults to <workspace>/amr-data/vita-stage/data/amr, the same
# data root the old script used. A path ending in /data/amr is treated as that
# data root: the tool's two-part pack root is the part before /data/amr, so its
# files and the app shaders get separate destinations:
#
#   <root>/data/amr/...       -> ux0:data/amr/...
#   <root>/app/shaders/*.gxp  -> ux0:app/AMRV00001/shaders/...
#   <root>/manifest.json      manifest + deployment plan stay host-side
#
# Any other destination is used as the pack root, so the data lands under
# <destination>/data/amr. The migration from the old copy-only script is
# documented in docs/DEPLOYMENT.md.
#
# The tool only creates directories and copies/validates files. It never
# deletes anything, never contacts a device, and writes no installer. Use a
# fresh destination; a non-empty one is refused.
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
dest="$repo/../amr-data/vita-stage/data/amr"
if [ "$#" -gt 0 ]; then
    case "$1" in
        --*) ;;
        *) dest=$1; shift ;;
    esac
fi

case "$dest" in
    */data/amr) root=${dest%/data/amr} ;;
    *) root=$dest ;;
esac

exec python3 "$repo/tools/amr_stage_pack.py" stage --out "$root" "$@"
