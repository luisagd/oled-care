// SPDX-License-Identifier: GPL-2.0
/*
 * Stands in for amdgpu in the test virtual machine: a PCI driver of that name with a built-in screen and
 * the two functions oled_shift hooks. Write "<how> <what>" to the call parameter, then read the result:
 *	how: check (test-only commit), show, tear, external (another screen), error (the function fails)
 *	what: primary, overlay, cursor
 */
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_atomic_state_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_drv.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode_config.h>
#include <drm/drm_plane.h>

struct dc_scaling_info {
	struct { int x, y, width, height; } src_rect, dst_rect, clip_rect;
	int scaling_quality[8];
};

struct dc_cursor_position {
	u32 x, y, x_hotspot, y_hotspot;
	bool enable, translate_by_source;
};

enum { PRIMARY, OVERLAY, CURSOR, PLANES };

static struct drm_device *drm;
static struct drm_plane planes[PLANES];
static struct drm_plane_state states[PLANES];
static struct drm_crtc crtc;
static struct drm_crtc_state crtc_state;
static struct drm_connector screen;
static bool fail;
static char result[64] = "none";

int amdgpu_dm_plane_fill_dc_scaling_info(void *adev, const struct drm_plane_state *state,
					 struct dc_scaling_info *info);
int amdgpu_dm_plane_get_cursor_position(struct drm_plane *plane, struct drm_crtc *crtc,
					struct dc_cursor_position *position);

__attribute__((noipa)) int amdgpu_dm_plane_fill_dc_scaling_info(void *adev, const struct drm_plane_state *state,
								struct dc_scaling_info *info)
{
	memset(info, 0, sizeof(*info));
	info->dst_rect.x = state->crtc_x;
	info->dst_rect.y = state->crtc_y;
	info->dst_rect.width = state->crtc_w;
	info->dst_rect.height = state->crtc_h;
	info->clip_rect = info->dst_rect;
	return fail ? -EINVAL : 0;
}

__attribute__((noipa)) int amdgpu_dm_plane_get_cursor_position(struct drm_plane *plane, struct drm_crtc *crtc,
							       struct dc_cursor_position *position)
{
	position->enable = true;
	position->x = max(plane->state->crtc_x, 0);
	position->y = max(plane->state->crtc_y, 0);
	position->x_hotspot = max(-plane->state->crtc_x, 0);
	position->y_hotspot = max(-plane->state->crtc_y, 0);
	return fail ? -EINVAL : 0;
}

static int call_set(const char *val, const struct kernel_param *kp)
{
	static const char * const names[] = { "primary", "overlay", "cursor" };
	struct __drm_crtcs_state entry = { .ptr = &crtc, .new_state = &crtc_state };
	typeof(*states[0].state) *commit;
	char how[16], what[16];
	int i;

	if (!drm || sscanf(val, "%15s %15s", how, what) != 2)
		return -EINVAL;
	i = match_string(names, PLANES, what);
	if (i < 0)
		return i;

	commit = kzalloc(sizeof(*commit), GFP_KERNEL);
	if (!commit)
		return -ENOMEM;
	commit->dev = drm;
	commit->crtcs = &entry;
	states[i].state = strcmp(how, "check") ? NULL : commit;
	states[i].ignore_damage_clips = false;
	crtc_state.async_flip = !strcmp(how, "tear");
	crtc_state.connector_mask = drm_connector_mask(&screen) << !strcmp(how, "external");
	fail = !strcmp(how, "error");

	if (i == CURSOR) {
		struct dc_cursor_position c = {};

		amdgpu_dm_plane_get_cursor_position(&planes[i], &crtc, &c);
		snprintf(result, sizeof(result), "%u,%u hidden %u,%u", c.x, c.y, c.x_hotspot, c.y_hotspot);
	} else {
		struct dc_scaling_info s;

		amdgpu_dm_plane_fill_dc_scaling_info(NULL, &states[i], &s);
		snprintf(result, sizeof(result), "%d,%d clip %d,%d%s", s.dst_rect.x, s.dst_rect.y, s.clip_rect.x,
			 s.clip_rect.y, states[i].ignore_damage_clips ? " full" : "");
	}
	states[i].state = NULL;
	kfree(commit);
	return 0;
}

static int call_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%s\n", result);
}

static const struct kernel_param_ops call_ops = { .set = call_set, .get = call_get };
module_param_cb(call, &call_ops, NULL, 0644);

/* Test-only commits on two CPUs without a pause, as when a compositor probes while a frame is shown. */
static int checker(void *unused)
{
	struct __drm_crtcs_state entry = { .ptr = &crtc, .new_state = &crtc_state };
	typeof(*states[0].state) *commit = kzalloc(sizeof(*commit), GFP_KERNEL);
	struct drm_plane_state state = states[PRIMARY];
	struct dc_scaling_info s;

	if (!commit)
		return -ENOMEM;
	commit->dev = drm;
	commit->crtcs = &entry;
	state.state = commit;
	for (;;) {
		amdgpu_dm_plane_fill_dc_scaling_info(NULL, &state, &s);
		cond_resched();
	}
}

static int checkers_set(const char *val, const struct kernel_param *kp)
{
	int i;

	for (i = 0; i < 2; i++) {
		struct task_struct *task = kthread_run(checker, NULL, "checker%d", i);

		if (IS_ERR(task))
			return PTR_ERR(task);
	}
	return 0;
}

static const struct kernel_param_ops checkers_ops = { .set = checkers_set };
module_param_cb(checkers, &checkers_ops, NULL, 0200);

static const struct drm_plane_funcs plane_funcs = {
	.destroy = drm_plane_cleanup,
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
};
static const struct drm_crtc_funcs crtc_funcs = {
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
};
static const struct drm_connector_funcs connector_funcs = {
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};
static const struct drm_mode_config_funcs mode_funcs = {
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};
static const struct drm_driver driver = {
	.driver_features = DRIVER_MODESET | DRIVER_ATOMIC,
	.name = "fake_amdgpu",
	.desc = "oled_shift test",
};

static int probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	static const u32 formats[] = { DRM_FORMAT_XRGB8888 };
	static const enum drm_plane_type types[] = {
		DRM_PLANE_TYPE_PRIMARY, DRM_PLANE_TYPE_OVERLAY, DRM_PLANE_TYPE_CURSOR
	};
	static const struct drm_rect places[] = {
		DRM_RECT_INIT(0, 0, 2880, 1800), DRM_RECT_INIT(100, 50, 300, 40), DRM_RECT_INIT(-3, 50, 64, 64)
	};
	struct drm_device *dev = drm_dev_alloc(&driver, &pdev->dev);
	int ret, i;

	if (IS_ERR(dev))
		return PTR_ERR(dev);
	ret = drmm_mode_config_init(dev);
	if (ret)
		return ret;
	dev->mode_config.funcs = &mode_funcs;

	for (i = 0; i < PLANES; i++) {
		ret = drm_universal_plane_init(dev, &planes[i], 1, &plane_funcs, formats, ARRAY_SIZE(formats), NULL,
					       types[i], NULL);
		if (ret)
			return ret;
		states[i].plane = &planes[i];
		states[i].crtc = &crtc;
		states[i].crtc_x = places[i].x1;
		states[i].crtc_y = places[i].y1;
		states[i].crtc_w = drm_rect_width(&places[i]);
		states[i].crtc_h = drm_rect_height(&places[i]);
		planes[i].state = &states[i];
	}
	ret = drm_crtc_init_with_planes(dev, &crtc, &planes[PRIMARY], &planes[CURSOR], &crtc_funcs, NULL);
	if (ret)
		return ret;
	crtc_state.crtc = &crtc;
	crtc_state.mode.hdisplay = 2880;
	crtc_state.mode.vdisplay = 1800;
	crtc.state = &crtc_state;

	ret = drm_connector_init(dev, &screen, &connector_funcs, DRM_MODE_CONNECTOR_eDP);
	if (ret)
		return ret;
	pci_set_drvdata(pdev, dev);
	drm = dev;
	return 0;
}

/* QEMU's "edu" device. No remove and no module exit: the machine is switched off afterwards. */
static const struct pci_device_id ids[] = { { PCI_DEVICE(0x1234, 0x11e8) }, {} };
static struct pci_driver fake = { .name = "amdgpu", .id_table = ids, .probe = probe };

static int __init fake_init(void)
{
	return pci_register_driver(&fake);
}
module_init(fake_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Fake amdgpu for testing oled_shift");
