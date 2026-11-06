#!/bin/sh
# SPDX-License-Identifier: MIT
# Started by kwin_wayland inside the nested session (see tests/nested.sh).
{
    echo "export DBUS_SESSION_BUS_ADDRESS='$DBUS_SESSION_BUS_ADDRESS'"
    echo "export WAYLAND_DISPLAY='$WAYLAND_DISPLAY'"
    echo "export XDG_CONFIG_HOME='$XDG_CONFIG_HOME'"
} > "$OLEDCARE_TEST_DIR/env"

plasmashell --no-respawn >"$OLEDCARE_TEST_DIR/plasmashell.log" 2>&1 &
konsole >/dev/null 2>&1 &
wait
