#!/bin/sh
# SPDX-License-Identifier: MIT
# Interleaved A/B measurement: alternates the effect off/on in fixed slots so
# background activity affects both sides equally.
#
#   tools/ab-measure.sh [rounds=4] [seconds-per-slot=30] [label]
set -eu
here=$(dirname "$0")
rounds=${1:-4}
secs=${2:-30}
label=${3:-ab}

dbus() { qdbus6 org.kde.KWin /OledCare "$@"; }
trap 'dbus setEnabled true >/dev/null 2>&1 || true' EXIT

lines=""
i=0
while [ "$i" -lt "$rounds" ]; do
    for state in false true; do
        dbus setEnabled "$state" >/dev/null
        sleep 2
        out=$("$here/measure-power.sh" "$secs" x 2>/dev/null)
        g=$(echo "$out" | sed -n 's/.*gpu_busy=\([0-9.]*\)%.*/\1/p')
        p=$(echo "$out" | sed -n 's/.*power=\([0-9.]*\) W.*/\1/p')
        echo "round $i enabled=$state gpu_busy=$g% power=${p}W"
        lines="$lines$state $g $p
"
    done
    i=$((i + 1))
done
printf '%s' "$lines" | awk -v l="$label" '
    { n[$1]++; g[$1] += $2; p[$1] += $3 }
    END { printf "%s: off gpu_busy=%.2f%% power=%.3fW | on gpu_busy=%.2f%% power=%.3fW\n",
          l, g["false"] / n["false"], p["false"] / n["false"], g["true"] / n["true"], p["true"] / n["true"] }'
