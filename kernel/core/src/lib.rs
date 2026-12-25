// SPDX-License-Identifier: GPL-2.0
//! The decisions of oled_shift: what the user asked for, when it may show, and where things land.
//!
//! shim.c owns everything that touches the kernel. Nothing here allocates, panics or calls out;
//! check-core.sh refuses the build otherwise.
#![cfg_attr(not(test), no_std)]
#![deny(unsafe_op_in_unsafe_fn, clippy::undocumented_unsafe_blocks)]

use core::mem::{offset_of, size_of};

/// Largest shift in each direction, in pixels.
pub const MAX: i32 = 8;

/// The driver rejects planes with less than this visible (`MIN_VIEWPORT_SIZE`, doubled for width).
const VISIBLE_MIN_W: i32 = 24;
const VISIBLE_MIN_H: i32 = 12;

const EINVAL: i32 = 22;
const ERANGE: i32 = 34;

/// `struct rect` of amdgpu. check-driver.sh compares these layouts with the real ones on every build.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Rect {
    x: i32,
    y: i32,
    width: i32,
    height: i32,
}

/// The start of `struct dc_scaling_info`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Scaling {
    src: Rect,
    dst: Rect,
    clip: Rect,
}

/// The start of `struct dc_cursor_position`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Cursor {
    x: u32,
    y: u32,
    x_hotspot: u32,
    y_hotspot: u32,
    /// A C `bool`, read as a byte so that no value of it can be invalid.
    enable: u8,
}

const _: () = {
    assert!(size_of::<Rect>() == 16);
    assert!(offset_of!(Scaling, dst) == 16 && offset_of!(Scaling, clip) == 32);
    assert!(offset_of!(Cursor, x_hotspot) == 8 && offset_of!(Cursor, enable) == 16);
};

/// An x,y offset in one word, so the shim can load and store it in one go.
#[repr(transparent)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Offset(u32);

impl Offset {
    /// `None` if it is further than [`MAX`].
    fn new(x: i32, y: i32) -> Option<Self> {
        let allowed = -MAX..=MAX;
        (allowed.contains(&x) && allowed.contains(&y)).then_some(Self((x as u16 as u32) << 16 | y as u16 as u32))
    }

    fn x(self) -> i32 {
        (self.0 >> 16) as i16 as i32
    }

    fn y(self) -> i32 {
        self.0 as i16 as i32
    }
}

/// Take a whole number off the front of `text`. Huge ones saturate, which [`Offset::new`] refuses.
fn number(text: &mut &[u8]) -> Option<i32> {
    let mut negative = false;
    if let [sign @ (b'-' | b'+'), rest @ ..] = *text {
        negative = *sign == b'-';
        *text = rest;
    }
    let mut value = None;
    while let [digit @ b'0'..=b'9', rest @ ..] = *text {
        value = Some(value.unwrap_or(0i32).saturating_mul(10).saturating_add((*digit - b'0') as i32));
        *text = rest;
    }
    value.map(|v| if negative { -v } else { v })
}

fn parse(text: &[u8]) -> Result<Offset, i32> {
    let mut text = text.trim_ascii();
    let x = number(&mut text).ok_or(-EINVAL)?;
    let [b',', rest @ ..] = text else { return Err(-EINVAL) };
    text = rest;
    let y = number(&mut text).ok_or(-EINVAL)?;
    if !text.is_empty() {
        return Err(-EINVAL);
    }
    Offset::new(x, y).ok_or(-ERANGE)
}

/// Pixels of a side that stay on screen.
fn visible(pos: i32, size: i32, screen: i32) -> i32 {
    pos.saturating_add(size).min(screen).saturating_sub(pos.max(0))
}

/// Shift one axis of the cursor. The hardware takes no negative position: past the left or top edge the
/// position is 0 and the hotspot is the hidden part, which must stay smaller than the cursor.
fn shift_axis(pos: &mut u32, hidden: &mut u32, delta: i32, size: u32) {
    let at = (*pos as i32).saturating_sub(*hidden as i32).saturating_add(delta);
    *pos = at.max(0) as u32;
    *hidden = at.min(0).unsigned_abs().min(size.saturating_sub(1));
}

/// Read "x,y" into `out`. Returns 0, -EINVAL or -ERANGE; `out` only changes on 0.
///
/// # Safety
/// `text` must point to `len` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn oled_shift_parse(text: *const u8, len: usize, out: &mut Offset) -> i32 {
    // SAFETY: the caller promises `len` readable bytes, and nothing writes to them during the call.
    match parse(unsafe { core::slice::from_raw_parts(text, len) }) {
        Ok(offset) => {
            *out = offset;
            0
        }
        Err(errno) => errno,
    }
}

/// The offset to use from this plane on. A new one is taken only where a frame starts: at the main plane,
/// which the driver handles first, so all planes of a frame move together. Not for tearing frames, because
/// those may not move planes.
#[unsafe(no_mangle)]
pub extern "C" fn oled_shift_latch(
    shown: Offset,
    wanted: Offset,
    showing: bool,
    primary: bool,
    tearing: bool,
) -> Offset {
    if showing && primary && !tearing { wanted } else { shown }
}

/// Move a plane as if the compositor had asked for that position. Sizes never change, so the driver treats
/// it as a position update and needs no extra bandwidth. Returns false and leaves the plane alone if too
/// little of it would stay visible.
#[unsafe(no_mangle)]
pub extern "C" fn oled_shift_plane(plane: &mut Scaling, by: Offset, screen_w: i32, screen_h: i32) -> bool {
    let x = plane.dst.x.saturating_add(by.x());
    let y = plane.dst.y.saturating_add(by.y());
    if visible(x, plane.dst.width, screen_w) < VISIBLE_MIN_W || visible(y, plane.dst.height, screen_h) < VISIBLE_MIN_H {
        return false;
    }
    plane.dst.x = x;
    plane.dst.y = y;
    plane.clip.x = plane.clip.x.saturating_add(by.x());
    plane.clip.y = plane.clip.y.saturating_add(by.y());
    true
}

/// Move the hardware cursor along with the picture. A hidden cursor stays untouched.
#[unsafe(no_mangle)]
pub extern "C" fn oled_shift_cursor(cursor: &mut Cursor, by: Offset, width: u32, height: u32) {
    if cursor.enable != 0 {
        shift_axis(&mut cursor.x, &mut cursor.x_hotspot, by.x(), width);
        shift_axis(&mut cursor.y, &mut cursor.y_hotspot, by.y(), height);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const W: i32 = 2880;
    const H: i32 = 1800;
    const CURSOR: u32 = 256;

    fn offsets() -> impl Iterator<Item = (i32, i32, Offset)> {
        (-MAX..=MAX).flat_map(|x| (-MAX..=MAX).map(move |y| (x, y, Offset::new(x, y).unwrap())))
    }

    fn plane(x: i32, y: i32, width: i32, height: i32) -> Scaling {
        let rect = Rect { x, y, width, height };
        Scaling { src: Rect { x: 0, y: 0, ..rect }, dst: rect, clip: rect }
    }

    #[test]
    fn offset_keeps_both_values() {
        for (x, y, offset) in offsets() {
            assert_eq!((offset.x(), offset.y()), (x, y));
        }
        assert_eq!(Offset::new(0, 0), Some(Offset(0)));
        for (x, y) in [(MAX + 1, 0), (0, -MAX - 1), (65536, 0), (i32::MIN, i32::MAX)] {
            assert_eq!(Offset::new(x, y), None);
        }
    }

    #[test]
    fn parse_accepts_every_offset() {
        for (x, y, offset) in offsets() {
            for text in [format!("{x},{y}"), format!("{x},{y}\n"), format!(" {x:+},{y:+} \n")] {
                assert_eq!(parse(text.as_bytes()), Ok(offset), "{text:?}");
            }
        }
    }

    #[test]
    fn parse_refuses_the_rest() {
        for text in [
            "", "\n", "1", "1,", ",1", "-", "-,1", "1,-", "--1,1", "1;2", "1,2,3", "1, 2", "1,2x", "a,b", "1.5,0",
            "\0", "1,2\0",
        ] {
            assert_eq!(parse(text.as_bytes()), Err(-EINVAL), "{text:?}");
        }
        for text in ["9,0", "0,-9", "65536,0", "4294967296,0", "-99999999999999999999,0"] {
            assert_eq!(parse(text.as_bytes()), Err(-ERANGE), "{text:?}");
        }
    }

    #[test]
    fn parse_survives_any_short_text() {
        let letters = b"-+0189, \n\0x\xff";
        for a in letters {
            for b in letters {
                for c in letters {
                    for d in letters {
                        let _ = parse(&[*a, *b, *c, *d]);
                    }
                }
            }
        }
    }

    #[test]
    fn exported_parse_leaves_out_alone_on_error() {
        let mut out = Offset(7);
        // SAFETY: pointer and length come from the same string.
        assert_eq!(unsafe { oled_shift_parse(b"99,0".as_ptr(), 4, &mut out) }, -ERANGE);
        assert_eq!(out, Offset(7));
    }

    #[test]
    fn latch_only_when_a_normal_frame_starts() {
        let (old, new) = (Offset::new(1, 1).unwrap(), Offset::new(2, 2).unwrap());
        for bits in 0..8 {
            let (showing, primary, tearing) = (bits & 1 != 0, bits & 2 != 0, bits & 4 != 0);
            let expected = if bits == 3 { new } else { old };
            assert_eq!(oled_shift_latch(old, new, showing, primary, tearing), expected);
        }
    }

    #[test]
    fn full_screen_plane_always_moves() {
        for (x, y, by) in offsets() {
            let before = plane(0, 0, W, H);
            let mut after = before;
            assert!(oled_shift_plane(&mut after, by, W, H));
            assert_eq!(after, Scaling { src: before.src, ..plane(x, y, W, H) });
        }
    }

    #[test]
    fn planes_near_edges_move_or_stay_whole() {
        let (mut moved, mut kept) = (0, 0);
        for (x, y, by) in offsets() {
            for at in [-100, -9, -8, -1, 0, 1, 8, 1000, W - 30, W - 24, W - 1] {
                for size in [1, 24, 32, 300, W] {
                    let before = plane(at, 50, size, 40);
                    let mut after = before;
                    if oled_shift_plane(&mut after, by, W, H) {
                        assert_eq!(after, Scaling { src: before.src, ..plane(at + x, 50 + y, size, 40) });
                        assert!(visible(after.dst.x, size, W) >= VISIBLE_MIN_W);
                        moved += 1;
                    } else {
                        assert_eq!(after, before);
                        kept += 1;
                    }
                }
            }
        }
        assert!(moved > 0 && kept > 0);
    }

    #[test]
    fn absurd_planes_do_not_overflow() {
        for (_, _, by) in offsets() {
            for at in [i32::MIN, i32::MAX] {
                for size in [i32::MIN, 0, i32::MAX] {
                    oled_shift_plane(&mut plane(at, at, size, size), by, W, H);
                }
            }
        }
    }

    #[test]
    fn cursor_follows_the_picture() {
        for (x, y, by) in offsets() {
            for at in -(CURSOR as i32) + 1..600 {
                let (pos, hidden) = (at.max(0) as u32, at.min(0).unsigned_abs());
                let mut c = Cursor { x: pos, y: pos, x_hotspot: hidden, y_hotspot: hidden, enable: 1 };
                oled_shift_cursor(&mut c, by, CURSOR, CURSOR);
                for (pos, hidden, delta) in [(c.x, c.x_hotspot, x), (c.y, c.y_hotspot, y)] {
                    assert!(pos == 0 || hidden == 0);
                    assert!(hidden < CURSOR);
                    assert!(pos as i32 - hidden as i32 == at + delta || hidden == CURSOR - 1);
                }
            }
        }
    }

    #[test]
    fn hidden_or_empty_cursor_is_safe() {
        let by = Offset::new(-8, -8).unwrap();
        let hidden = Cursor { x: 5, y: 5, x_hotspot: 0, y_hotspot: 0, enable: 0 };
        let mut c = hidden;
        oled_shift_cursor(&mut c, by, CURSOR, CURSOR);
        assert_eq!(c, hidden);
        c = Cursor { x: u32::MAX, y: 0, x_hotspot: 0, y_hotspot: u32::MAX, enable: 1 };
        oled_shift_cursor(&mut c, by, 0, 0);
        assert_eq!((c.x_hotspot, c.y_hotspot), (0, 0));
    }
}
