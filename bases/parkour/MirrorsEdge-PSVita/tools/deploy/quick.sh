#!/usr/bin/env bash
set -euo pipefail
export PYTHONUTF8=1
if [[ ${1:-} == prepare && -n ${WSL_DISTRO_NAME:-} ]]; then
    if [[ -e /tmp/release.lock ]] || /mnt/c/Windows/System32/tasklist.exe /FI 'IMAGENAME eq MirrorsEdge.exe' |
            grep -qi '^MirrorsEdge.exe'; then
        echo 'trial refused: a release or the PC game is running' >&2
        exit 1
    fi
fi
exec python3 -B "$(dirname "$0")/quick.py" "$@"
