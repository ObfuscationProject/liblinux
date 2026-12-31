/* SPDX-License-Identifier: MIT */
/*
 * The native desktop as a client of the graphics core. It takes the mode that the screen prefers
 * and keeps one buffer on it. The supervisor writes into the buffer and says which part is new.
 */
#include <drm/clients/drm_client_setup.h>
#include <drm/drm_client.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_drv.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_modes.h>
#include <drm/drm_plane.h>
#include <drm/drm_print.h>
#include <drm/drm_rect.h>

#include "runtime.h"

static struct drm_client_dev client;
static struct drm_client_buffer *buffer;
/* Between a new mode and a picture on its way. */
static DEFINE_MUTEX(turn);

/* Pages that the supervisor can reach. A card with memory of its own is for later. */
static struct ll_buffer *pages_of(const struct drm_client_buffer *from)
{
	const struct drm_gem_shmem_object *const object = to_drm_gem_shmem_obj(from->fb->obj[0]);

	return object->pages ? (struct ll_buffer *)object->pages[0]->private : NULL;
}

static int commit(void)
{
	const int error = drm_client_modeset_commit(&client);
	struct drm_plane *plane;

	/*
	 * A driver uploads a new buffer whole and says so in the state of its plane. The note stays
	 * in every later copy of the state, which would make each small change a whole upload.
	 */
	drm_for_each_plane(plane, client.dev)
		if (!error && plane->state && plane->state->fb == buffer->fb)
			plane->state->ignore_damage_clips = false;
	return error;
}

static int light(void)
{
	struct drm_client_buffer *before = buffer, *next = buffer;
	unsigned int width = 0, height = 0, refresh = 0;
	struct drm_mode_set *set;
	int error;

	error = drm_client_modeset_probe(&client, 0, 0);
	if (error)
		return error;
	mutex_lock(&client.modeset_mutex);
	drm_client_for_each_modeset(set, &client) {
		if (!set->mode || !set->num_connectors)
			continue;
		width = max_t(unsigned int, width, set->mode->hdisplay);
		height = max_t(unsigned int, height, set->mode->vdisplay);
		refresh = refresh ? refresh : (unsigned int)drm_mode_vrefresh(set->mode);
	}
	mutex_unlock(&client.modeset_mutex);
	if (!width || !height) {
		ll_screen_new(&(ll_screen){ 0 });
		return 0;
	}
	if (!next || next->fb->width != width || next->fb->height != height) {
		next = drm_client_framebuffer_create(&client, width, height, DRM_FORMAT_XRGB8888);
		if (IS_ERR(next))
			return (int)PTR_ERR(next);
		if (!pages_of(next)) {
			drm_client_buffer_delete(next);
			return -EOPNOTSUPP;
		}
	}
	mutex_lock(&client.modeset_mutex);
	drm_client_for_each_modeset(set, &client)
		set->fb = set->mode && set->num_connectors ? next->fb : NULL;
	mutex_unlock(&client.modeset_mutex);
	buffer = next;
	/* Somebody else may show a picture now. Ours comes when they are done. */
	error = commit();
	if (error == -EBUSY)
		error = 0;
	if (before && before != next)
		drm_client_buffer_delete(before);
	ll_screen_new(&(ll_screen){ .width = width, .height = height, .pitch = next->fb->pitches[0],
				    .format = DRM_FORMAT_XRGB8888, .refresh = refresh, .set = pages_of(next)->id });
	return error;
}

static int hotplug(struct drm_client_dev *unused)
{
	int error;

	(void)unused;
	mutex_lock(&turn);
	error = light();
	mutex_unlock(&turn);
	if (error)
		ll_log("the screen did not start: %d", error);
	return error;
}

static int restore(struct drm_client_dev *unused, bool force)
{
	(void)unused, (void)force;
	return buffer ? commit() : 0;
}

static void unregister(struct drm_client_dev *unused)
{
	(void)unused;
	mutex_lock(&turn);
	ll_screen_new(&(ll_screen){ 0 });
	if (buffer)
		drm_client_buffer_delete(buffer);
	buffer = NULL;
	mutex_unlock(&turn);
	drm_client_release(&client);
}

static const struct drm_client_funcs functions = {
	.unregister = unregister,
	.restore = restore,
	.hotplug = hotplug,
};

/* The driver calls this one when its device is registered. */
void drm_client_setup(struct drm_device *dev, const struct drm_format_info *format)
{
	int error;

	(void)format;
	client = (struct drm_client_dev){ 0 };
	buffer = NULL;
	error = drm_client_init(dev, &client, "native", &functions);
	if (error) {
		ll_log("no native picture: %d", error);
		return;
	}
	drm_client_register(&client);
}

int ll_screen_show(u32 x, u32 y, u32 width, u32 height)
{
	int error = -ENODEV;

	mutex_lock(&turn);
	if (buffer && (!width || !height || x > buffer->fb->width || width > buffer->fb->width - x ||
		       y > buffer->fb->height || height > buffer->fb->height - y))
		error = -EINVAL;
	else if (buffer)
		error = drm_client_framebuffer_flush(buffer, &(struct drm_rect){ (int)x, (int)y, (int)(x + width),
										  (int)(y + height) });
	mutex_unlock(&turn);
	return error;
}
