#!/usr/bin/env bash
# Builds our side of the bench, runs every case in two processes, writes one table (run_all.py).
#   all.sh BUILD OUT.tsv [--tables DIR] [--before OLD.tsv] [case ...]
# The environment names the program of the PC and the data: see README.md. PC_BENCH_PYTHON is the Python with unicorn.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "$1" && pwd); out=$2; shift 2
case $out in /*) ;; *) out=$PWD/$out ;; esac
nice -n 5 ninja -j2 -C "$build" pc_function_host > "$out.build.log" 2>&1 || { grep -m20 -E 'error|Undefined|duplicate' -A6 "$out.build.log"; exit 2; }
export PC_BENCH_HOST=$build/pc_function_host PYTHONDONTWRITEBYTECODE=1
exec nice -n 5 "${PC_BENCH_PYTHON:-python3}" "$here/run_all.py" --jobs "${PC_BENCH_JOBS:-2}" --out "$out" "$@"
