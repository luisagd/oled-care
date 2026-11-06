# kwin-effect-oled-care

OLED burn-in protection for KDE Plasma 6 on Wayland, as a native KWin effect.

- **Pixel shift**: moves the whole built-in display by one physical pixel every 3 min, within ±4 px. Integer translation, no scaling or blur; the vacated edge is black.
- **Panel dimming**: Plasma panels on that display drop to 60 % brightness after the pointer has been away for 30 s; hover or opening any panel popup restores them instantly.
- **Idle black screen**: after 2 min without input the display goes black until any input. Power management still turns the panel off on its own schedule.
- **Battery**: by default everything pauses on battery and resumes when plugged in (UPower). Can be set to pause only the shift, or nothing.
- **Pausing**: the shift returns to 0 (direct scanout stays available) while a fullscreen window is on the display or a video player inhibits idle; the black screen respects "block screen locking" and screensaver inhibitions. External monitors are not touched.

Requires KWin 6.8. KWin only loads a plugin built for its exact version, so rebuild after each KWin update.

## Install

Arch: `cd packaging/arch && makepkg -si`, then enable *OLED Care* in System Settings → Desktop Effects.

Other: `./install.sh` (builds, installs the plugin with sudo, enables it for your user). `./uninstall.sh [--purge]` removes it.

Build deps: cmake, extra-cmake-modules, ninja, vulkan-headers, KWin/KF6 headers.

## Use

- Settings: System Settings → Desktop Effects → OLED Care (configure button), or `~/.config/kwinrc` (see `config/oledcare.kwinrc`).
- Toggle everything: Meta+Ctrl+O, or `qdbus6 org.kde.KWin /OledCare toggle`.
- State: `qdbus6 org.kde.KWin /OledCare status`.

## Emergency disable

From a terminal or a TTY (Ctrl+Alt+F3, log in as yourself):

```
oled-care-disable
```

It sets `[Plugins] oledcareEnabled=false` in kwinrc and tells KWin to unload the effect. Without the script:

```
kwriteconfig6 --file kwinrc --group Plugins --key oledcareEnabled false
DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$(id -u)/bus qdbus6 org.kde.KWin /KWin reconfigure
```

Last resort: `sudo rm /usr/lib/qt6/plugins/kwin/effects/plugins/oledcare.so` and log in again.

## License

MIT. Uses the public KWin effect API only; no KWin code is copied. The compiled plugin links against KWin (GPL-2.0-or-later), so the combined binary is distributed under GPL terms. MIT is GPL-compatible.

Design notes and measurements: [docs/DESIGN.md](docs/DESIGN.md).
