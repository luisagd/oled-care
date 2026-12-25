#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Try the module on the real screen for about 40 seconds. It always unloads itself, even if this terminal dies.
# Usage: sudo ./try.sh
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")

if [[ ${1:-} != run ]]; then
  [[ $EUID == 0 ]] || { echo "run it with sudo" >&2; exit 1; }
  start=$(date '+%F %T')
  systemd-run --quiet --wait --collect --unit=oled-shift-try "$here/try.sh" run || echo "the test failed, see below"
  journalctl --no-pager -o cat --since "$start" -u oled-shift-try
  echo "--- kernel messages"
  journalctl --no-pager -o short -k --since "$start"
  exit
fi

[[ $(modinfo -F vermagic "$here/oled_shift.ko") == "$(uname -r) "* ]] || { echo "built for another kernel, run make"; exit 1; }
grep -qs 1 /sys/class/power_supply/A*/online || { echo "plug in the charger first"; exit 1; }
for file in /sys/kernel/debug/dri/*/eDP-1/{replay_capability,replay_state,psr_state}; do
  [[ -e $file ]] && echo "$(basename "$file"): $(tr '\n' ' ' < "$file")"
done

params=/sys/module/oled_shift/parameters
trap '[[ ! -d $params ]] || { echo 0,0 > $params/offset; sleep 2; rmmod oled_shift; }; echo unloaded' EXIT
insmod "$here/oled_shift.ko"
for offset in 8,8 -8,-8; do
  echo "$offset" > $params/offset
  sleep 18
  echo "asked $offset, shown $(< $params/shown), moved $(< $params/planes_moved), skipped $(< $params/planes_skipped)"
done
