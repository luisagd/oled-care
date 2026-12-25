# KWin effect: design notes

## Research (KWin 6.8.1, effect API 0.237)

- `Effect::paintScreen(const RenderTarget &, const RenderViewport &, int mask, const Region &deviceRegion, LogicalOutput *)`
  is the hook. Zoom renders the scene into an offscreen `GLFramebuffer` and draws that texture translated/scaled,
  which costs a full-screen copy per frame.
- `RenderViewport(renderRect, scale, renderTarget, renderOffset)`: the projection is `ortho(renderRect * scale)`.
  `renderOffset` is not a translation (it shrinks the image, for letterboxing), but `renderRect` is: moving it by
  `px / scale` logical units moves every item by exactly `px` device pixels after rounding.
- KWin computes damage and occlusion in unshifted device coordinates (`WorkspaceScene::collectDamage`,
  `preparePaintSimpleScreen`). DRM `FB_DAMAGE_CLIPS` is always 0 (full frame), so panel self-refresh never sees
  partial damage from KWin.
- The plugin IID is `org.kde.kwin.EffectPluginFactory` + KWin version, so KWin rejects a build made for another
  version instead of loading it.
- No existing OLED/burn-in feature in KWin or Plasma 6.8. Related bugs are repaint glitches (482987, 485978).
- gamescope / Steam Deck OLED has no software pixel shift; Valve relies on panel compensation. The idea carried over:
  zero cost while paused (keep direct scanout).
- `KWin::IdleDetector(timeout, FollowsInhibitors)` is what KIdleTime uses inside KWin; it honours Wayland idle-inhibit
  (mpv, browsers). PowerDevil exposes the rest (`org.freedesktop.ScreenSaver.Inhibit`, battery applet "block
  sleep and screen locking") as `PolicyAgent.HasInhibition(ChangeScreenSettings=4)` with an `InhibitionsChanged`
  signal.

## Decisions

- **One KWin effect, no daemon.** Shift, dimming and black screen are all paint-time state inside KWin. If the effect
  is unloaded or KWin restarts, the state is gone, so a stuck black screen is impossible after the effect stops.
- **Shift without an offscreen buffer.** `paintScreen` passes a shifted `RenderViewport` down the chain, and repaints
  `damage ∪ damage + offset`. Windows are marked translucent while shifted so KWin's unshifted occlusion data cannot
  cull the wrong area. The vacated edge is cleared by KWin's own background clear (pad black); the other edge is
  cropped. Integer device pixels only: no resampling, no blur.
- **Walk.** Snake path over the (2R+1)² grid, run forwards then backwards (ping-pong), so each step is one pixel and
  there is never a jump. R=4, 3 min: 160 steps, 8 h per cycle. Starts at the centre.
- **Chain position -10**: outermost, so what other effects draw is shifted too.
- **Black screen without GL code**: the viewport is pointed at an empty region of the scene; KWin's renderer clears to
  black. Works with any renderer backend. The cursor is hidden while black.
- **Dismissal is double-guarded**: the idle detector's `resumed`, plus a zero-timeout detector that ignores inhibitors
  and fires on the very next input event, created for every blackout.
- **Pausing**
  - Fullscreen window on the protected output: offset returns to 0, the effect stops blocking direct scanout.
  - Wayland idle inhibitor: same. KWin has no change signal, so it is checked per frame while shifting (cheap list
    read) and at each tick while paused; resuming can lag by one interval.
  - PowerDevil screen inhibitions only suppress the black screen, not the shift: the battery applet's manual
    "block sleep and screen locking" reports the same inhibition and would otherwise disable the shift for good.
  - No protected output (lid closed, external only): everything off. Only that output is shifted or blacked out.
  - On battery (UPower `OnBattery`, read async and followed via `PropertiesChanged`, no polling): `OnBattery=PauseAll`
    (default) suspends everything; `PauseShift` keeps dimming and the black screen, which lower OLED power; `NoChange`.
- **Panel dimming** in `paintWindow` via `multiplyBrightness` (or opacity). Panels: dock windows of plasmashell.
  Restored instantly when the pointer is within the panel (2 px slack) or any plasmashell popup/menu/applet popup is
  open (Start menu, tray, calendar). Dimming fades in over 1 s. The brightness factor is applied in linear light, so
  60 % luminance looks like ~79 % in sRGB values.
- **Output detection**: `OutputName` if set, else the first `isInternal()` output, else the first `eDP*`.
- **Controls**: kcfg-backed config in `kwinrc [Effect-oledcare]`, a KCM in Desktop Effects, `Meta+Ctrl+O`,
  D-Bus `org.kde.KWin /OledCare` (`toggle`, `setEnabled`, `enabled`, `status`, `stepShift`, `startScreensaver`).
- **License**: MIT. Only the public KWin effect API is used; no KWin source was copied. The binary links libkwin
  (GPL-2.0-or-later), so the combined work is distributed under GPL terms.

## Direct scanout

A first version returned `blocksDirectScanout() == true` whenever the offset was non-zero. In KWin 6.8 that makes
`WorkspaceScene::overlayCandidates` return only the composited scene, so the cursor also lost its hardware plane and
every pointer move became a GPU composite (measured: 2.1 % → up to 11 % GPU busy while moving the mouse).

Now the effect attaches a `KWin::ItemEffect` to each window that intersects the protected output while the offset is
non-zero. Items with effects are never put on overlay/underlay planes or scanned out, so those windows are always
composited and shifted, while the cursor keeps its plane and other outputs keep direct scanout. The guards are
dropped as soon as the offset is 0 (paused, disabled, centre position). `blocksDirectScanout()` is only true while
the black screen is up, so a fullscreen window cannot bypass it.

The walk position is stored in `$XDG_STATE_HOME/oled-care-state`, not in kwinrc, because a kwinrc write makes KWin
reconfigure the effect (and would reset the idle timer).

## Known limitations

- The hardware cursor is not shifted, so clicks can be off by up to R device pixels (2 logical px at scale 2) from
  the shifted content.
- The tray clock is part of the panel window and is dimmed with it; it cannot be dimmed separately without editing
  the theme.
- Fullscreen apps (games, video, a fullscreen browser) are not shifted by default (`PauseOnFullscreen`).
- Shifting turns off occlusion culling on the protected output, so damaged regions draw overlapped windows too.
- Input that dismisses the black screen is delivered to the application under it (nothing is grabbed).
- Newly installed effects are not loaded by a KWin reconfigure; enable it in System Settings or call
  `loadEffect oledcare` once. Updated builds need a KWin restart (re-login) because the old library stays mapped.
- Must be rebuilt after every KWin update.

## Measurements

ASUS Vivobook S 14 (Radeon 860M), eDP-1 2880×1800@120, scale 2, on AC. `tools/ab-measure.sh`: effect off/on
interleaved in 30 s slots so background activity hits both sides; value = mean `gpu_busy_percent`.

| Scenario | Off | On |
|---|---|---|
| Idle desktop, shifted (offset ≠ 0) | 2.94 % | 4.07 % |
| Windowed 30 fps video, default (shift paused by mpv's inhibitor) | 5.08 % | 5.20 % |
| Windowed 30 fps video, shift forced on (`PauseShiftOnInhibit=false`) | 5.32 % | 7.30 % |
| First build (global scanout block), idle with pointer movement | 2.08 % | 5.68 % (slots up to 11.4 %) |

The idle cost comes from losing occlusion culling while shifted (a terminal repainting constantly was on screen).
With the offset at 0, paused, or disabled, the effect does nothing per frame.

With the default `OnBattery=PauseAll` the effect does nothing on battery, so it costs no battery at all; the
figures above apply while plugged in. With `PauseShift`/`NoChange`, measure discharge unplugged with
`tools/ab-measure.sh 4 60 idle`.
