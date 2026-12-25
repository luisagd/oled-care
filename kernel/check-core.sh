#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Stop the build if the compiled Rust code has anything that does not belong in a kernel module.
# Usage: check-core.sh <core.o>
set -euo pipefail
object=$1
fail() { echo "oled_shift: $1" >&2; rm -f "$object"; exit 1; }

# A panic, memcpy or anything else from Rust's core library would show up here.
extra=$(nm -u "$object" | awk '{print $2}' | grep -vx __x86_return_thunk || true)
[[ -z $extra ]] || fail "Rust code calls: $extra"

relocations=$(readelf -rW "$object")
! grep -q GOT <<<"$relocations" || fail "Rust code uses a GOT"

code=$(objdump -d --no-show-raw-insn "$object")
grep -q '<oled_shift_plane>:' <<<"$code" || fail "no Rust code in $object"
! grep -E '%[xyz]mm|%st|%mm[0-7]' <<<"$code" || fail "Rust code uses floating point or vector registers"
! grep -E '\b(call|jmp) +\*' <<<"$code" || fail "Rust code has an indirect call"
if grep -q __x86_return_thunk <<<"$relocations"; then
  ! grep -E '\bret' <<<"$code" || fail "Rust code has an unprotected return"
fi
