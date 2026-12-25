# Pixel shift: how it works

## Module (`kernel/`)

amdgpu computes the position of every plane in `amdgpu_dm_plane_fill_dc_scaling_info()` and of the hardware cursor in
`amdgpu_dm_plane_get_cursor_position()`. The module puts a kretprobe on both and adds an offset to the result, on the
built-in (eDP) screen only. The display hardware does the rest: no copy, no scaling, no extra bandwidth.

- `core/src/lib.rs` holds the decisions: parsing, when a new offset takes effect, plane and cursor positions. It is
  `no_std` Rust that calls nothing.
- `shim.c` holds the hooks and everything that reads kernel structs. The kernel's Rust API has no kprobes and no DRM
  planes or CRTCs, so this part is C.
- A new offset is taken when the primary plane of a frame is shown, so all planes of a frame move together. Tearing
  (async) flips keep the old one, because they may not move planes.

It depends on driver internals, so every build runs two checks and stops if one fails:

- `check-driver.sh`: the struct layouts, prototypes and call sites in that kernel's `amdgpu.ko` are the expected ones.
- `check-core.sh`: the Rust object has no panics, outside calls, vector registers or unprotected returns.

Parameters, in `/sys/module/oled_shift/parameters/`:

| | |
|---|---|
| `offset` | wanted offset as `x,y`, up to 8 pixels each way (writable by root) |
| `shown` | offset on screen now |
| `planes_moved`, `planes_skipped` | counters |

## Service (`shiftd/`)

Follows a snake path through all offsets within ±4 pixels, one pixel on one axis per step. A step is due every 3
minutes and then waits up to 3 more for the screen to turn off, a wheel turn or two fingers on the touchpad.

Mice and touchpads are opened only during that wait, and the kernel filters out everything but wheel and finger-count
events. Keyboards are never opened.

`oled-shiftd [seconds between steps] [seconds to wait]` changes the timing.

## Tests

```
make -C kernel test    # Rust unit tests and clippy
make -C kernel vm      # loads the module in QEMU against a fake amdgpu, and runs the service
sudo kernel/try.sh     # real screen: 8,8 then -8,-8, unloads itself after 40 s
```

Add `KERNEL=<version>` to build or test for another installed kernel.

## Limits

- amdgpu only. Tested on one laptop: ASUS Vivobook S 14 (M5406KA, DCN 3.5) with Linux 7.3.9 and 6.18.68.
- A new offset shows with the next frame, so a completely still screen moves only once something redraws.
- The edge the picture moves away from is black, at most 4 pixels wide.
