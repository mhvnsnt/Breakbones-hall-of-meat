#!/opt/homebrew/bin/bash
# Keep running after an ordinary validation flag. Restore is always a separate
# operator step, including after a hard stop.
set -uo pipefail
cd "$(dirname "$0")" || exit 1
export QUAL_PYTHON="${QUAL_PYTHON:-/opt/homebrew/bin/python3.12}"
ffprobe=${QUAL_FFPROBE:-/opt/homebrew/bin/ffprobe}
quit_delay=${QUAL_QUIT_DELAY:-10}
status=evidence/arm-status.tsv
mkdir -p evidence || exit 1
printf 'time\tarm\tdriver\tvalidation\tcores\n' > "$status" || exit 1
stop() {
    echo "$(date +%T) STOP $1" | tee -a evidence/session-status.log >&2
    exit "$2"
}
cores() {
    nice -n 10 "$QUAL_PYTHON" cores.py "$1" > "evidence/cores-$1.out" 2>&1
}
stage() {
    bash ./stage-after-backup.sh "$1" 2>&1 | tee "evidence/stage-$1.log" ||
        stop "stage $1 failed" 11
}
run_arm() {
    local arm=$1 driver validation core
    nice -n 10 "$QUAL_PYTHON" device.py run "$arm" 2>&1 | tee "evidence/$arm-driver.log"
    driver=${PIPESTATUS[0]}
    if [ "$driver" -ne 0 ]; then
        nice -n 10 "$QUAL_PYTHON" device.py quit 2>&1 | tee -a evidence/quit.log
        sleep "$quit_delay"
    fi
    nice -n 10 "$QUAL_PYTHON" summarize.py "$arm" > "evidence/$arm-validation.json" 2>&1
    validation=$?
    "$ffprobe" -v error -show_entries stream=codec_type,width,height:format=duration \
        -of json "evidence/$arm.mp4" > "evidence/$arm-video.json"
    cores "after-$arm"
    core=$?
    printf '%s\t%s\t%s\t%s\t%s\n' "$(date +%T)" "$arm" "$driver" "$validation" "$core" >> "$status" ||
        stop "cannot record $arm status" 15
    [ "$driver" -eq 0 ] || stop "$arm driver exit $driver" 12
    [ "$core" -eq 0 ] || stop "$arm core check exit $core" 13
    if [ "$validation" -ne 0 ]; then
        [ "$arm" != boot-workers ] || stop "boot-workers validation" 14
        echo "$(date +%T) $arm validation flagged" | tee -a evidence/session-status.log
    fi
}
plan=$(nice -n 10 "$QUAL_PYTHON" device.py plan) || stop "cannot plan session" 15
cores before || stop "core pre-check exit $?" 10
while read -r action target; do
    case "$action" in
        stage) stage "$target" ;;
        run) run_arm "$target" ;;
        *) stop "invalid plan action $action" 15 ;;
    esac
done <<< "$plan"
nice -n 10 "$QUAL_PYTHON" summarize.py > evidence/qualification.json
validation=$?
echo "$(date +%T) session done, summarize exit $validation" | tee -a evidence/session-status.log
exit "$validation"
