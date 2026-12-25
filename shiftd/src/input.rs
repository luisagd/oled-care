// SPDX-License-Identifier: GPL-2.0-only
//! Notice scrolling and touchpad gestures, straight from the kernel, so any desktop works.
//!
//! Only mice and touchpads are opened, only while a step is due, and the kernel is asked to pass on nothing
//! but wheel turns and "two or more fingers down". Keyboards are never opened.
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read};
use std::os::fd::AsRawFd;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;
use std::time::{Duration, Instant};

const EV_KEY: u16 = 1;
const EV_REL: u16 = 2;
/// REL_HWHEEL, REL_WHEEL and their high-resolution versions.
const WHEELS: [u16; 4] = [6, 8, 11, 12];
/// BTN_TOOL_DOUBLETAP, _TRIPLETAP and _QUADTAP: that many fingers on a touchpad.
const FINGERS: [u16; 3] = [0x14d, 0x14e, 0x14f];
/// Fingers down for less than this is a tap, not a scroll.
const TAP: Duration = Duration::from_millis(200);

/// Is `bit` set in a sysfs capabilities file? It holds 64-bit hex words, highest first.
fn has_bit(words: &str, bit: u16) -> bool {
    let word = words.split_whitespace().rev().nth(bit as usize / 64);
    word.and_then(|w| u64::from_str_radix(w, 16).ok()).is_some_and(|w| w >> (bit % 64) & 1 == 1)
}

fn scrolls(device: &Path) -> bool {
    let capabilities = |kind| fs::read_to_string(device.join("device/capabilities").join(kind)).unwrap_or_default();
    has_bit(&capabilities("rel"), 8) || has_bit(&capabilities("key"), FINGERS[0])
}

/// Ask the kernel to pass on only these codes of one event type. For type 0, the codes are event types.
fn only(device: &File, kind: u16, codes: &[u16]) -> io::Result<()> {
    #[repr(C)]
    struct InputMask {
        kind: u32,
        size: u32,
        bits: u64,
    }
    const EVIOCSMASK: libc::Ioctl = libc::_IOW::<InputMask>(b'E' as u32, 0x93);

    let mut bits = [0u8; 96];
    for code in codes {
        bits[*code as usize / 8] |= 1 << (code % 8);
    }
    let mask = InputMask { kind: kind as u32, size: bits.len() as u32, bits: bits.as_ptr() as u64 };
    // SAFETY: the kernel reads one InputMask and `size` bytes behind `bits`; both outlive the call.
    match unsafe { libc::ioctl(device.as_raw_fd(), EVIOCSMASK, &mask) } {
        0 => Ok(()),
        _ => Err(io::Error::last_os_error()),
    }
}

fn open(node: &Path) -> io::Result<File> {
    let device = OpenOptions::new().read(true).custom_flags(libc::O_NONBLOCK).open(node)?;
    only(&device, 0, &[0, EV_KEY, EV_REL])?;
    only(&device, EV_KEY, &FINGERS)?;
    only(&device, EV_REL, &WHEELS)?;
    Ok(device)
}

struct Device {
    file: File,
    /// Which of FINGERS are set, one bit each.
    held: u8,
    /// Since when two or more fingers are down.
    fingers: Option<Instant>,
}

impl Device {
    /// Between two and three fingers one code is set and another cleared, in either order.
    fn touch(&mut self, code: u16, down: bool) {
        if let Some(bit) = FINGERS.iter().position(|c| *c == code) {
            self.held = self.held & !(1 << bit) | (down as u8) << bit;
        }
        self.fingers = (self.held != 0).then(|| self.fingers.unwrap_or_else(Instant::now));
    }

    /// Take in everything that happened. Returns whether the wheel turned.
    fn update(&mut self) -> io::Result<bool> {
        const SIZE: usize = size_of::<libc::input_event>();
        let mut buffer = [0u8; SIZE * 32];
        let mut wheel = false;
        loop {
            let length = match self.file.read(&mut buffer) {
                Ok(0) => return Err(io::ErrorKind::UnexpectedEof.into()),
                Ok(length) => length,
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => return Ok(wheel),
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e),
            };
            for event in buffer[..length].as_chunks::<SIZE>().0 {
                // The last 8 bytes are type, code and value.
                let tail = &event[SIZE - 8..];
                let (kind, code) = (u16::from_ne_bytes([tail[0], tail[1]]), u16::from_ne_bytes([tail[2], tail[3]]));
                let down = tail[4..] != [0; 4];
                match kind {
                    EV_REL if WHEELS.contains(&code) => wheel = true,
                    EV_KEY => self.touch(code, down),
                    _ => {}
                }
            }
        }
    }
}

pub struct Scrolling(Vec<Device>);

impl Scrolling {
    pub fn watch() -> Self {
        let mut devices = Vec::new();
        for entry in fs::read_dir("/sys/class/input").into_iter().flatten().flatten() {
            let name = entry.file_name();
            if !name.as_encoded_bytes().starts_with(b"event") || !scrolls(&entry.path()) {
                continue;
            }
            match open(&Path::new("/dev/input").join(&name)) {
                Ok(file) => devices.push(Device { file, held: 0, fingers: None }),
                Err(e) => eprintln!("{}: {e}", name.display()),
            }
        }
        Self(devices)
    }

    /// Wait until the picture scrolls or `limit` passes. Returns whether it scrolled.
    pub fn wait(&mut self, limit: Duration) -> bool {
        let end = Instant::now() + limit;
        loop {
            let now = Instant::now();
            if self.0.iter().any(|d| d.fingers.is_some_and(|since| now - since >= TAP)) {
                return true;
            }
            if now >= end {
                return false;
            }
            let next = self.0.iter().filter_map(|d| d.fingers).map(|since| since + TAP).fold(end, Instant::min);
            let timeout = (next - now).as_millis() as i32 + 1;

            let mut polled: Vec<_> = (self.0.iter())
                .map(|d| libc::pollfd { fd: d.file.as_raw_fd(), events: libc::POLLIN, revents: 0 })
                .collect();
            // SAFETY: `polled` is a valid array of that length for the whole call.
            unsafe { libc::poll(polled.as_mut_ptr(), polled.len() as libc::nfds_t, timeout) };

            let mut wheel = false;
            // An unplugged device fails to read, and is dropped.
            self.0.retain_mut(|d| d.update().map(|turned| wheel |= turned).is_ok());
            if wheel {
                return true;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counts_fingers() {
        let mut pad = Device { file: File::open("/dev/null").unwrap(), held: 0, fingers: None };
        let [two, three, _] = FINGERS;
        pad.touch(two, true);
        let since = pad.fingers;
        assert!(since.is_some());
        for (code, down) in [(two, false), (three, true), (two, true), (three, false)] {
            pad.touch(code, down);
        }
        assert!(pad.fingers.is_some());
        pad.touch(two, false);
        assert!(pad.fingers.is_none());
    }

    #[test]
    fn reads_real_capabilities() {
        // Touchpad, mouse and keyboard as this laptop reports them.
        assert!(has_bit("e520 10000 0 0 0 0", FINGERS[0]));
        assert!(has_bit("1943", 8));
        assert!(!has_bit("0", 8));
        assert!(!has_bit("402000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe", FINGERS[0]));
        assert!(!has_bit("", 8));
    }
}
