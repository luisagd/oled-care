#!/bin/sh
# SPDX-License-Identifier: MIT
# Average GPU busy % and battery discharge power over a time window.
# Run on battery, with the screen brightness fixed, once with the effect
# paused and once active (e.g. `qdbus6 org.kde.KWin /OledCare setEnabled false`).
#
#   tools/measure-power.sh [seconds=60] [label]
set -eu
secs=${1:-60}
label=${2:-sample}

gpu=""
for f in /sys/class/drm/card*/device/gpu_busy_percent; do
    [ -r "$f" ] && gpu=$f && break
done
bat=""
for b in /sys/class/power_supply/BAT*; do
    [ -d "$b" ] && bat=$b && break
done

power_uw() {
    if [ -n "$bat" ] && [ -r "$bat/power_now" ]; then
        cat "$bat/power_now"
    elif [ -n "$bat" ] && [ -r "$bat/current_now" ] && [ -r "$bat/voltage_now" ]; then
        echo $(( $(cat "$bat/current_now") * $(cat "$bat/voltage_now") / 1000000 ))
    else
        # upower reports W; convert to uW.
        upower -i "$(upower -e | grep -m1 BAT)" | awk '/energy-rate/ {printf "%d\n", $2 * 1000000}'
    fi
}

status=$( [ -n "$bat" ] && cat "$bat/status" || echo unknown )
[ "$status" = "Discharging" ] || echo "warning: battery status is '$status'; power figures need Discharging" >&2

n=0 gsum=0 psum=0
while [ "$n" -lt "$secs" ]; do
    g=0
    [ -n "$gpu" ] && g=$(cat "$gpu")
    p=$(power_uw)
    gsum=$((gsum + g))
    psum=$((psum + p))
    n=$((n + 1))
    sleep 1
done
awk -v l="$label" -v n="$n" -v g="$gsum" -v p="$psum" \
    'BEGIN { printf "%s: %ds  gpu_busy=%.2f%%  power=%.3f W\n", l, n, g / n, p / n / 1000000 }'
