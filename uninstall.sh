#!/bin/sh
# SPDX-License-Identifier: MIT
# Disable the effect, then remove the files installed by install.sh.
#   ./uninstall.sh          keep settings in kwinrc
#   ./uninstall.sh --purge  also delete the [Effect-oledcare] settings
set -eu
cd "$(dirname "$0")"

if command -v oled-care-disable >/dev/null 2>&1; then
    oled-care-disable
else
    sh tools/oled-care-disable
fi

if [ -f build/install_manifest.txt ]; then
    xargs -d '\n' sudo rm -fv < build/install_manifest.txt
else
    plugins=$(qtpaths6 --query QT_INSTALL_PLUGINS)
    sudo rm -fv "$plugins/kwin/effects/plugins/oledcare.so" \
        "$plugins/kwin/effects/configs/kwin_oledcare_config.so" \
        /usr/bin/oled-care-disable \
        /usr/share/libalpm/hooks/oled-care-kwin-upgrade.hook
fi

if [ "${1:-}" = "--purge" ]; then
    for key in Active OutputName OnBattery ShiftEnabled ShiftInterval ShiftRadius DimEnabled DimDelay DimLevel \
        DimMode ScreensaverEnabled ScreensaverDelay PauseOnFullscreen PauseShiftOnInhibit \
        ScreensaverRespectsInhibit; do
        kwriteconfig6 --file kwinrc --group Effect-oledcare --key "$key" --delete
    done
    kwriteconfig6 --file kwinrc --group Plugins --key oledcareEnabled --delete
fi
echo "OLED Care removed."
