#!/bin/sh
# SPDX-License-Identifier: MIT
# Run the build-tree effect inside a nested, windowed KWin with its own D-Bus
# session and a throwaway config, so the real session is never touched.
#
#   tests/nested.sh [state-dir]
#
# The nested session's env (bus address, wayland socket) is written to
# <state-dir>/env so other shells can talk to it:
#   . <state-dir>/env; qdbus6 org.kde.KWin /OledCare status
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
state=${1:-$(mktemp -d -t oledcare-nested.XXXXXX)}
mkdir -p "$state/config"
export OLEDCARE_TEST_DIR="$state"

cfg="$state/config/kwinrc"
kwriteconfig6 --file "$cfg" --group Plugins --key oledcareEnabled true
# The nested output is not a built-in panel, so name it explicitly.
kwriteconfig6 --file "$cfg" --group Effect-oledcare --key OutputName WL-0
kwriteconfig6 --file "$cfg" --group Effect-oledcare --key DimDelay 3
kwriteconfig6 --file "$cfg" --group Effect-oledcare --key ScreensaverDelay 15

# Lockscreen integration stays on (it provides org.freedesktop.ScreenSaver for
# SimulateUserActivity) but never locks by itself.
kwriteconfig6 --file "$state/config/kscreenlockerrc" --group Daemon --key Autolock false
kwriteconfig6 --file "$state/config/kscreenlockerrc" --group Daemon --key LockOnResume false

export XDG_CONFIG_HOME="$state/config"
export XDG_STATE_HOME="$state/state"
export QT_PLUGIN_PATH="$root/build/bin${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
export QT_LOGGING_RULES="kwin_effect_oledcare.debug=true"

echo "state dir: $state"
cleanup() {
    # D-Bus-activated helpers (kded, kdeconnectd, portals, ...) outlive the
    # nested session; stop everything that carries this state dir.
    for pid in $(pgrep -u "$(id -u)"); do
        if grep -qz "XDG_CONFIG_HOME=$state/config" "/proc/$pid/environ" 2>/dev/null; then
            kill "$pid" 2>/dev/null || true
        fi
    done
}
trap cleanup EXIT INT TERM

dbus-run-session -- kwin_wayland --socket oledcare-test --width 1440 --height 900 --scale 2 \
    "$root/tests/nested-session.sh" || true
