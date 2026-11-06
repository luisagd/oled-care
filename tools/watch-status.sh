#!/bin/sh
# SPDX-License-Identifier: MIT
# Print a timestamped line whenever the effect's state changes (debug aid).
#   tools/watch-status.sh [minutes=20]
mins=${1:-20}
end=$(( $(date +%s) + mins * 60 ))
prev=""
while [ "$(date +%s)" -lt "$end" ]; do
    s=$(timeout 5 qdbus6 org.kde.KWin /OledCare status 2>&1 | sed 's/ dimmed=[0-9.]*/ dimmed=&/; s/dimmed= dimmed=/dimmed=/')
    # Ignore fade progress so only real transitions are printed.
    key=$(echo "$s" | sed 's/dimmed=0\.[0-9]*/dimmed=fading/')
    if [ "$key" != "$prev" ]; then
        echo "$(date +%T) $s"
        prev=$key
    fi
    sleep 1
done
