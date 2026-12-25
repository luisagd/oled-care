#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Stop the build unless this kernel's amdgpu still matches what oled_shift.c relies on.
# Usage: check-driver.sh [kernel version]
set -euo pipefail
kernel=${1:-$(uname -r)}
modules=/usr/lib/modules/$kernel
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail() { echo "oled_shift: amdgpu in $kernel changed: $1" >&2; exit 1; }

module=$(find "$modules/kernel/drivers/gpu/drm/amd/amdgpu" -name 'amdgpu.ko*' | head -1)
[[ -n $module ]] || fail "module not found"
case $module in
  *.zst) zstd -dqf "$module" -o "$tmp/amdgpu.ko" ;;
  *.xz) xz -dc "$module" > "$tmp/amdgpu.ko" ;;
  *) cp "$module" "$tmp/amdgpu.ko" ;;
esac

# offsets <struct>: "member offset size" per line
offsets() {
  pahole --btf_base "$modules/build/vmlinux" -C "$1" "$tmp/amdgpu.ko" |
    sed -nE 's/^\s.*\s\**(\w+);\s+\/\*\s+([0-9]+)\s+([0-9]+) \*\/$/\1 \2 \3/p'
}
expect() { # expect <struct> <member offset size>...
  local struct=$1 line have; shift
  have=$(offsets "$struct")
  for line in "$@"; do grep -qxF "$line" <<<"$have" || fail "struct $struct, expected '$line'"; done
}
expect rect 'x 0 4' 'y 4 4' 'width 8 4' 'height 12 4'
expect dc_scaling_info 'src_rect 0 16' 'dst_rect 16 16' 'clip_rect 32 16'
expect dc_cursor_position 'x 0 4' 'y 4 4' 'x_hotspot 8 4' 'y_hotspot 12 4' 'enable 16 1'

prototype() {
  pfunct --btf_base "$modules/build/vmlinux" -f "$1" "$tmp/amdgpu.ko" | tr -s ' \n' ' ' | sed 's/ *; *$//'
}
[[ $(prototype amdgpu_dm_plane_fill_dc_scaling_info) == \
  *'(struct amdgpu_device * adev, const struct drm_plane_state * state, struct dc_scaling_info * scaling_info)'* ]] ||
  fail "arguments of amdgpu_dm_plane_fill_dc_scaling_info"
[[ $(prototype amdgpu_dm_plane_get_cursor_position) == \
  *'(struct drm_plane * plane, struct drm_crtc * crtc, struct dc_cursor_position * position)'* ]] ||
  fail "arguments of amdgpu_dm_plane_get_cursor_position"

# If the compiler had inlined a call, the hook would silently miss it.
calls=$(readelf -rW "$tmp/amdgpu.ko")
(( $(grep -c ' amdgpu_dm_plane_fill_dc_scaling_info ' <<<"$calls") >= 3 )) || fail "a plane call was inlined"
(( $(grep -c ' amdgpu_dm_plane_get_cursor_position ' <<<"$calls") >= 2 )) || fail "a cursor call was inlined"
echo "oled_shift: amdgpu in $kernel matches"
