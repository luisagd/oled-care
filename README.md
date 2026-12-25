# oled-care

Burn-in protection for OLED laptops on Linux. Two independent parts:

- **oled-shift**: moves the picture by one pixel every few minutes, while you scroll if possible. A kernel module and a small service, for any desktop on amdgpu.
- **KWin effect**: dims the Plasma panels and blacks out the idle screen. Has its own pixel shift for other GPUs. Needs KWin 6.8.

If you use both, turn off *Pixel shift* in the effect, or the picture moves twice.

## Install

On Arch:

```
git clone https://github.com/luisagd/oled-care
cd oled-care/packaging/oled-shift-dkms         # or kwin-effect-oled-care
makepkg -si
```

oled-shift needs the headers of your kernel, and starts with:

```
sudo systemctl enable --now oled-shift
```

Enable the effect in System Settings → Desktop Effects → OLED Care. Rebuild it after every KWin update.

On other distributions, `./install.sh` builds and installs the effect.

## Uninstall

```
sudo systemctl disable --now oled-shift
sudo pacman -R oled-shift-dkms
```

```
oled-care-disable
sudo pacman -R kwin-effect-oled-care
```

`oled-care-disable` also works from a TTY if the effect misbehaves.

## Status

oled-shift is new and hooks into amdgpu internals. It has been tested on one laptop, and refuses to build if the driver has changed. Details: [pixel shift](docs/pixel-shift.md), [KWin effect](docs/kwin-effect.md).

## License

GPL-2.0-only for `kernel/` and `shiftd/`, MIT for the rest.
