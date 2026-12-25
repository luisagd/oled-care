// SPDX-License-Identifier: GPL-2.0
/*
 * oled_shift: move the whole picture on an AMD laptop's built-in screen by a few pixels.
 *
 * amdgpu computes where each plane lands in amdgpu_dm_plane_fill_dc_scaling_info() and where the hardware
 * cursor lands in amdgpu_dm_plane_get_cursor_position(). This adds an offset to both results.
 *
 *	echo 2,-1 > /sys/module/oled_shift/parameters/offset
 *
 * A new offset shows from the next frame the compositor draws. Unloading the module removes it the same way.
 *
 * This file is only the part that has to be C: the hooks and the kernel's own structs, which the kernel's
 * Rust support does not cover. Every decision is in core/src/lib.rs.
 */
#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/ptrace.h>
#include <drm/drm_atomic.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_plane.h>

/* core/src/lib.rs. An offset is x in the high half and y in the low half, both signed; 0 is no shift. */
int oled_shift_parse(const char *text, size_t len, u32 *out);
u32 oled_shift_latch(u32 shown, u32 wanted, bool showing, bool primary, bool tearing);
bool oled_shift_plane(void *scaling_info, u32 by, int screen_w, int screen_h);
void oled_shift_cursor(void *cursor_position, u32 by, u32 width, u32 height);

static u32 wanted;	/* set by the user */
static u32 shown;	/* what the picture on screen uses; the cursor follows this one */
static struct drm_device *screen_dev;
static u32 screen_mask;	/* the built-in screen's bit in drm_crtc_state.connector_mask */

static unsigned long planes_moved, planes_skipped;
module_param(planes_moved, ulong, 0444);
MODULE_PARM_DESC(planes_moved, "Planes moved so far");
module_param(planes_skipped, ulong, 0444);
MODULE_PARM_DESC(planes_skipped, "Planes left alone because too little would stay visible");

static int offset_set(const char *val, const struct kernel_param *kp)
{
	u32 new;
	int ret = oled_shift_parse(val, strlen(val), &new);

	if (!ret)
		WRITE_ONCE(wanted, new);
	return ret;
}

static int offset_get(char *buf, const struct kernel_param *kp)
{
	u32 now = READ_ONCE(*(u32 *)kp->arg);

	return sysfs_emit(buf, "%d,%d\n", (s16)(now >> 16), (s16)now);
}

static const struct kernel_param_ops offset_ops = { .set = offset_set, .get = offset_get };
module_param_cb(offset, &offset_ops, &wanted, 0644);
MODULE_PARM_DESC(offset, "Pixels to move the picture, as x,y");

static const struct kernel_param_ops shown_ops = { .get = offset_get };
module_param_cb(shown, &shown_ops, &shown, 0444);
MODULE_PARM_DESC(shown, "Offset of the picture on screen now");

static bool on_builtin_screen(const struct drm_crtc *crtc, const struct drm_crtc_state *state)
{
	return crtc->dev == screen_dev && state && (state->connector_mask & screen_mask);
}

struct plane_call {
	struct drm_plane_state *state;
	void *result;
};

/* int amdgpu_dm_plane_fill_dc_scaling_info(adev, const struct drm_plane_state *, struct dc_scaling_info *) */
static int plane_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct plane_call *call = (void *)ri->data;

	call->state = (void *)regs_get_kernel_argument(regs, 1);
	call->result = (void *)regs_get_kernel_argument(regs, 2);
	return 0;
}

static int plane_return(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct plane_call *call = (void *)ri->data;
	struct drm_plane_state *state = call->state;
	struct drm_crtc *crtc = state->crtc;
	struct drm_crtc_state *crtc_state;
	u32 now;
	/* DRM clears ->state when a checked update becomes the current one, just before it is shown. */
	bool showing = !state->state;

	/* The function returns int, so the upper half of the register means nothing. */
	if ((int)regs_return_value(regs) || !crtc)
		return 0;
	crtc_state = showing ? crtc->state : drm_atomic_get_new_crtc_state(state->state, crtc);
	if (!on_builtin_screen(crtc, crtc_state))
		return 0;

	now = oled_shift_latch(READ_ONCE(shown), READ_ONCE(wanted), showing, state->plane == crtc->primary,
			       crtc_state->async_flip);
	/* Checks run while frames are shown. Writing from one could put back an offset that was just replaced. */
	if (showing)
		WRITE_ONCE(shown, now);
	if (!now)
		return 0;

	if (!oled_shift_plane(call->result, now, crtc_state->mode.hdisplay, crtc_state->mode.vdisplay)) {
		planes_skipped++;
		return 0;
	}
	/* Damage is in unshifted coordinates. Ask for full frames, for panels that only refresh changed areas. */
	if (showing)
		state->ignore_damage_clips = true;
	planes_moved++;
	return 0;
}

static struct kretprobe plane_probe = {
	.kp.symbol_name = "amdgpu_dm_plane_fill_dc_scaling_info",
	.entry_handler = plane_entry,
	.handler = plane_return,
	.data_size = sizeof(struct plane_call),
	.maxactive = 64,
};

struct cursor_call {
	struct drm_plane *plane;
	struct drm_crtc *crtc;
	void *result;
};

/* int amdgpu_dm_plane_get_cursor_position(struct drm_plane *, struct drm_crtc *, struct dc_cursor_position *) */
static int cursor_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct cursor_call *call = (void *)ri->data;

	call->plane = (void *)regs_get_kernel_argument(regs, 0);
	call->crtc = (void *)regs_get_kernel_argument(regs, 1);
	call->result = (void *)regs_get_kernel_argument(regs, 2);
	return 0;
}

static int cursor_return(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct cursor_call *call = (void *)ri->data;
	u32 now = READ_ONCE(shown);

	if ((int)regs_return_value(regs) || !now || !call->crtc || !on_builtin_screen(call->crtc, call->crtc->state))
		return 0;
	oled_shift_cursor(call->result, now, call->plane->state->crtc_w, call->plane->state->crtc_h);
	return 0;
}

static struct kretprobe cursor_probe = {
	.kp.symbol_name = "amdgpu_dm_plane_get_cursor_position",
	.entry_handler = cursor_entry,
	.handler = cursor_return,
	.data_size = sizeof(struct cursor_call),
	.maxactive = 64,
};

static struct kretprobe *probes[] = { &plane_probe, &cursor_probe };

/* Find the one amdgpu device with a built-in screen. */
static int find_screen(void)
{
	struct drm_connector_list_iter iter;
	struct drm_connector *connector;
	struct pci_dev *pdev = NULL;

	for_each_pci_dev(pdev) {
		struct drm_device *dev;

		if (!pdev->driver || strcmp(pdev->driver->name, "amdgpu"))
			continue;
		dev = pci_get_drvdata(pdev);
		if (!dev || !drm_core_check_feature(dev, DRIVER_ATOMIC))
			continue;

		drm_connector_list_iter_begin(dev, &iter);
		drm_for_each_connector_iter(connector, &iter) {
			if (connector->connector_type == DRM_MODE_CONNECTOR_eDP) {
				screen_dev = dev;
				screen_mask = drm_connector_mask(connector);
				break;
			}
		}
		drm_connector_list_iter_end(&iter);
		if (screen_dev) {
			drm_dev_get(screen_dev);
			pci_dev_put(pdev);
			return 0;
		}
	}
	return -ENODEV;
}

static int __init oled_shift_init(void)
{
	int ret = find_screen();

	if (ret) {
		pr_err("no built-in screen on an amdgpu device\n");
		return ret;
	}
	ret = register_kretprobes(probes, ARRAY_SIZE(probes));
	if (ret) {
		pr_err("cannot hook amdgpu (%d)\n", ret);
		drm_dev_put(screen_dev);
		return ret;
	}
	pr_info("ready\n");
	return 0;
}

static void __exit oled_shift_exit(void)
{
	unregister_kretprobes(probes, ARRAY_SIZE(probes));
	if (plane_probe.nmissed || cursor_probe.nmissed)
		pr_warn("missed %d planes, %d cursor moves\n", plane_probe.nmissed, cursor_probe.nmissed);
	drm_dev_put(screen_dev);
}

module_init(oled_shift_init);
module_exit(oled_shift_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Pixel shift for built-in OLED screens on amdgpu");
MODULE_VERSION("0.1.0");
MODULE_SOFTDEP("pre: amdgpu");
