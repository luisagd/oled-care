#!/bin/sh
# SPDX-License-Identifier: MIT
# Build, install system-wide (needs sudo for the plugin files only) and enable
# the effect for the current user. Use the PKGBUILD instead on Arch if you
# prefer pacman to track the files.
#
#   ./install.sh            build, install, enable
#   ./install.sh --no-enable
set -eu
cd "$(dirname "$0")"

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build

if [ "${1:-}" != "--no-enable" ]; then
    kwriteconfig6 --file kwinrc --group Plugins --key oledcareEnabled true
    # Reconfigure alone does not pick up a newly installed effect; load it explicitly.
    qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect oledcare >/dev/null 2>&1 || true
    echo "OLED Care enabled. Settings: System Settings > Desktop Effects > OLED Care."
fi
echo "Emergency disable (works from a TTY): oled-care-disable"
