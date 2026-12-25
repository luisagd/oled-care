// SPDX-License-Identifier: GPL-2.0-only
//! A snake path through every offset, forwards then backwards, so each step is one pixel on one axis.

pub const RADIUS: i32 = 4;
const SIDE: usize = 2 * RADIUS as usize + 1;
const PATH: usize = SIDE * SIDE;
/// Steps until the walk repeats.
pub const CYCLE: usize = 2 * PATH - 2;
/// The step with no shift.
pub const CENTER: usize = PATH / 2;

pub fn offset(step: usize) -> (i32, i32) {
    let step = step % CYCLE;
    let at = if step < PATH { step } else { CYCLE - step };
    let (row, along) = (at / SIDE, at % SIDE);
    let column = if row.is_multiple_of(2) { along } else { SIDE - 1 - along };
    (column as i32 - RADIUS, row as i32 - RADIUS)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn every_step_is_one_pixel() {
        for step in 0..CYCLE {
            let ((x, y), (next_x, next_y)) = (offset(step), offset(step + 1));
            assert_eq!((x - next_x).abs() + (y - next_y).abs(), 1, "step {step}");
        }
    }

    #[test]
    fn visits_everything_and_starts_centered() {
        let seen: HashSet<_> = (0..CYCLE).map(offset).collect();
        assert_eq!(seen.len(), PATH);
        assert!(seen.iter().all(|(x, y)| x.abs() <= RADIUS && y.abs() <= RADIUS));
        assert_eq!(offset(CENTER), (0, 0));
    }
}
