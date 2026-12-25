// SPDX-License-Identifier: GPL-2.0-only
//! Moves the picture one pixel every few minutes through the oled_shift kernel module, at a moment when it is
//! hard to see: while scrolling or while the screen is off. If neither comes, it moves anyway.
//!
//! Usage: oled-shiftd [seconds between steps] [seconds to wait for a good moment]
mod input;
mod walk;

use std::path::PathBuf;
use std::time::{Duration, Instant};
use std::{env, error::Error, fs, thread};

const OFFSET: &str = "/sys/module/oled_shift/parameters/offset";
const SCREEN_CHECK: Duration = Duration::from_secs(10);

/// Is the built-in screen off? If there is no way to tell, no.
fn screen_off() -> bool {
    let connectors = fs::read_dir("/sys/class/drm").into_iter().flatten().flatten();
    connectors
        .filter(|c| c.file_name().to_string_lossy().contains("-eDP-"))
        .any(|c| fs::read_to_string(c.path().join("dpms")).is_ok_and(|state| state.trim() == "Off"))
}

/// Wait for a moment when a step is hard to see, at most `patience`. Returns what it was.
fn good_moment(patience: Duration) -> &'static str {
    let end = Instant::now() + patience;
    let mut scrolling = input::Scrolling::watch();
    loop {
        if screen_off() {
            return "screen off";
        }
        let left = end.saturating_duration_since(Instant::now());
        if left.is_zero() {
            return "waited long enough";
        }
        if scrolling.wait(left.min(SCREEN_CHECK)) {
            return "scrolling";
        }
    }
}

fn show(step: usize) -> Result<(), Box<dyn Error>> {
    let (x, y) = walk::offset(step);
    fs::write(OFFSET, format!("{x},{y}")).map_err(|e| format!("{OFFSET}: {e}. Is the oled_shift module loaded?").into())
}

fn main() -> Result<(), Box<dyn Error>> {
    let seconds = |n, default| env::args().nth(n).map_or(Ok(default), |a| a.parse()).map(Duration::from_secs);
    let (interval, patience) = (seconds(1, 180)?, seconds(2, 180)?);

    // Go on where the last run stopped, or frequent restarts would favor the center.
    let state = env::var_os("STATE_DIRECTORY").map(|dir| PathBuf::from(dir).join("step"));
    let saved = state.as_ref().and_then(|file| fs::read_to_string(file).ok()?.trim().parse::<usize>().ok());
    let mut step = saved.map_or(walk::CENTER, |step| step % walk::CYCLE);
    show(step)?;

    loop {
        thread::sleep(interval);
        let moment = good_moment(patience);
        step = (step + 1) % walk::CYCLE;
        show(step)?;
        let (x, y) = walk::offset(step);
        println!("{x},{y} ({moment})");
        if let Some(file) = &state
            && let Err(e) = fs::write(file, step.to_string())
        {
            eprintln!("{}: {e}", file.display());
        }
    }
}
