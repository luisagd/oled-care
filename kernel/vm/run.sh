#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Boot an installed kernel in a virtual machine and run init.c in it. Nothing is loaded on this computer.
# Usage: run.sh [kernel version]
set -euo pipefail
kernel=${1:-$(uname -r)}
here=$(dirname "$(readlink -f "$0")")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

mkdir -p "$tmp"/root/{proc,sys,dev}
cc -static -O2 -Wall -Wextra -Werror -o "$tmp/root/init" "$here/init.c"
strip --strip-debug -o "$tmp/root/oled_shift.ko" "$here/../oled_shift.ko"
strip --strip-debug -o "$tmp/root/fake_amdgpu.ko" "$here/fake_amdgpu.ko"
zstd -dqf "$(find "/usr/lib/modules/$kernel" -name 'uinput.ko.zst')" -o "$tmp/root/uinput.ko"
RUSTFLAGS='-C target-feature=+crt-static' cargo build --quiet --release --target x86_64-unknown-linux-gnu \
  --manifest-path "$here/../../shiftd/Cargo.toml" --target-dir "$tmp/shiftd"
cp "$tmp/shiftd/x86_64-unknown-linux-gnu/release/oled-shiftd" "$tmp/root/"
(cd "$tmp/root" && find . | cpio --quiet -o -H newc) > "$tmp/initramfs"

timeout 90 qemu-system-x86_64 -accel kvm -cpu host -smp 4 -m 1G -nodefaults -display none -no-reboot \
  -device edu -serial stdio -kernel "/usr/lib/modules/$kernel/vmlinuz" -initrd "$tmp/initramfs" \
  -append 'console=ttyS0 panic=-1 loglevel=5' < /dev/null > "$tmp/log" 2>&1 || true

tr -d '\r' < "$tmp/log" | grep -aE '^(ok|FAIL|reloaded|VM RESULT)|oled_shift|fake_amdgpu' || true
if grep -aE 'WARNING:|BUG:|Oops|Call Trace|general protection|Kernel panic|rcu.*stall' "$tmp/log" ||
  ! grep -aq 'VM RESULT: pass' "$tmp/log"; then
  tail -60 "$tmp/log" >&2
  echo "oled_shift: VM test failed on $kernel" >&2
  exit 1
fi
echo "oled_shift: VM test passed on $kernel"
