// SPDX-License-Identifier: MIT
/* The VDE's video planes, through the DRM atomic interface */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>

#include "frame.h"

#define MAX_OBJECTS		8
#define MAX_PLANES		64
#define MAX_MODES		128
#define MAX_PROPS		64
#define MAX_ITEMS		(MAX_PLANES * 12 + 8)
#define PLANE_OVERLAY		0

#define COLOR_BT601		0
#define COLOR_BT709		1
#define COLOR_LIMITED		0
#define COLOR_FULL		1

/* older toolchains keep these to the kernel */
#ifndef DRM_MODE_OBJECT_PLANE
#define DRM_MODE_OBJECT_CRTC		0xcccccccc
#define DRM_MODE_OBJECT_CONNECTOR	0xc0c0c0c0
#define DRM_MODE_OBJECT_PLANE		0xeeeeeeee
#endif

#define PTR(x)			((uint64_t)(uintptr_t)(x))

struct window {
	uint32_t plane;
	/* these properties are each plane's own */
	uint32_t encoding, range;
	/* asked for, and on the screen */
	struct a1_frame *next, *shown;
	uint32_t next_fb, shown_fb;
	uint32_t x, y;
	bool changed;
};

struct a1_display {
	int fd;
	uint32_t crtc, connector;
	uint32_t mode_blob;
	uint32_t width, height;
	bool active;
	/* of the one colour conversion */
	uint32_t colors;
	/* planes the console may have left on */
	uint32_t other[MAX_PLANES];
	unsigned int num_other;
	struct window windows[A1_DISPLAY_WINDOWS];
	unsigned int num_windows;
	struct {
		uint32_t crtc_active, crtc_mode, connector_crtc;
		uint32_t fb, crtc, src[4], dst[4];
	} props;
};

/* one atomic request, the properties of an object next to each other */
struct request {
	uint32_t objs[MAX_PLANES + 2], counts[MAX_PLANES + 2];
	uint32_t props[MAX_ITEMS];
	uint64_t values[MAX_ITEMS];
	unsigned int num_objs, num;
};

static int drm_io(int fd, unsigned long request, void *arg)
{
	int ret;

	do
		ret = ioctl(fd, request, arg);
	while (ret < 0 && (errno == EINTR || errno == EAGAIN));

	return ret < 0 ? -errno : 0;
}

static void req_add(struct request *r, uint32_t obj, uint32_t prop,
		    uint64_t value)
{
	if (!r->num_objs || r->objs[r->num_objs - 1] != obj) {
		r->objs[r->num_objs] = obj;
		r->counts[r->num_objs++] = 0;
	}
	r->counts[r->num_objs - 1]++;
	r->props[r->num] = prop;
	r->values[r->num++] = value;
}

static int req_commit(struct a1_display *d, struct request *r, uint32_t flags)
{
	struct drm_mode_atomic req = {
		.flags = flags, .count_objs = r->num_objs,
		.objs_ptr = PTR(r->objs), .count_props_ptr = PTR(r->counts),
		.props_ptr = PTR(r->props), .prop_values_ptr = PTR(r->values),
	};

	return drm_io(d->fd, DRM_IOCTL_MODE_ATOMIC, &req);
}

/* the ID of an object's property by name, 0 if it has none */
static uint32_t find_prop(int fd, uint32_t obj, uint32_t type,
			  const char *name, uint64_t *value)
{
	uint32_t ids[MAX_PROPS];
	uint64_t values[MAX_PROPS];
	struct drm_mode_obj_get_properties get = {
		.props_ptr = PTR(ids), .prop_values_ptr = PTR(values),
		.count_props = MAX_PROPS, .obj_id = obj, .obj_type = type,
	};
	unsigned int i;

	if (drm_io(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &get))
		return 0;
	for (i = 0; i < get.count_props && i < MAX_PROPS; i++) {
		struct drm_mode_get_property prop = { .prop_id = ids[i] };

		if (drm_io(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) ||
		    strncmp(prop.name, name, sizeof(prop.name)))
			continue;
		if (value)
			*value = values[i];
		return ids[i];
	}

	return 0;
}

static bool connector_wanted(uint32_t type, enum a1_output output)
{
	if (output == A1_OUTPUT_HDMI)
		return type == DRM_MODE_CONNECTOR_HDMIA;
	if (output == A1_OUTPUT_VGA)
		return type == DRM_MODE_CONNECTOR_VGA;

	return true;
}

static int find_mode(struct a1_display *d, uint32_t id, enum a1_output output,
		     uint32_t width, uint32_t height,
		     struct drm_mode_modeinfo *mode)
{
	struct drm_mode_get_connector conn = { .connector_id = id };
	struct drm_mode_modeinfo *modes;
	unsigned int i;
	int ret;

	ret = drm_io(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
	if (ret)
		return ret;
	/* 2 is disconnected, 3 unknown, which VGA may be */
	if (!connector_wanted(conn.connector_type, output) ||
	    conn.connection == 2 || !conn.count_modes)
		return -ENODEV;
	modes = calloc(MAX_MODES, sizeof(*modes));
	if (!modes)
		return -ENOMEM;
	conn = (struct drm_mode_get_connector) {
		.connector_id = id, .modes_ptr = PTR(modes),
		.count_modes = MAX_MODES,
	};
	ret = drm_io(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
	if (!ret)
		ret = -ENODEV;
	for (i = 0; i < conn.count_modes && i < MAX_MODES && ret == -ENODEV;
	     i++) {
		if (width && (modes[i].hdisplay != width ||
			      modes[i].vdisplay != height))
			continue;
		if (modes[i].flags & DRM_MODE_FLAG_INTERLACE)
			continue;
		*mode = modes[i];
		ret = 0;
	}
	free(modes);

	return ret;
}

static int find_output(struct a1_display *d, enum a1_output output,
		       uint32_t width, uint32_t height)
{
	uint32_t crtcs[MAX_OBJECTS], connectors[MAX_OBJECTS];
	struct drm_mode_card_res res = {
		.crtc_id_ptr = PTR(crtcs), .count_crtcs = MAX_OBJECTS,
		.connector_id_ptr = PTR(connectors),
		.count_connectors = MAX_OBJECTS,
	};
	struct drm_mode_modeinfo mode;
	struct drm_mode_create_blob blob = {
		.data = PTR(&mode), .length = sizeof(mode),
	};
	unsigned int i;
	int ret;

	ret = drm_io(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res);
	if (ret)
		return ret;
	if (!res.count_crtcs)
		return -ENODEV;
	d->crtc = crtcs[0];
	ret = -ENODEV;
	for (i = 0; i < res.count_connectors && i < MAX_OBJECTS; i++) {
		ret = find_mode(d, connectors[i], output, width, height, &mode);
		if (!ret)
			break;
	}
	if (ret)
		return ret;
	d->connector = connectors[i];
	d->width = mode.hdisplay;
	d->height = mode.vdisplay;
	ret = drm_io(d->fd, DRM_IOCTL_MODE_CREATEPROPBLOB, &blob);
	d->mode_blob = blob.blob_id;

	return ret;
}

static bool plane_is_video(int fd, uint32_t id)
{
	uint32_t formats[16];
	struct drm_mode_get_plane plane = {
		.plane_id = id, .count_format_types = 16,
		.format_type_ptr = PTR(formats),
	};
	uint64_t type = ~0ull;
	unsigned int i;

	if (!find_prop(fd, id, DRM_MODE_OBJECT_PLANE, "type", &type) ||
	    type != PLANE_OVERLAY || drm_io(fd, DRM_IOCTL_MODE_GETPLANE, &plane))
		return false;
	for (i = 0; i < plane.count_format_types && i < 16; i++)
		if (formats[i] == DRM_FORMAT_NV12)
			return true;

	return false;
}

/* the first 28 are one layer: the driver lists it before the PIP layer */
static int find_planes(struct a1_display *d)
{
	static const char * const src[] = { "SRC_X", "SRC_Y", "SRC_W", "SRC_H" };
	static const char * const dst[] = { "CRTC_X", "CRTC_Y", "CRTC_W",
					    "CRTC_H" };
	uint32_t ids[MAX_PLANES], id;
	struct drm_mode_get_plane_res res = {
		.plane_id_ptr = PTR(ids), .count_planes = MAX_PLANES,
	};
	unsigned int i;
	bool ok = true;
	int ret;

	ret = drm_io(d->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res);
	if (ret)
		return ret;
	for (i = 0; i < res.count_planes && i < MAX_PLANES; i++) {
		if (d->num_windows < A1_DISPLAY_WINDOWS &&
		    plane_is_video(d->fd, ids[i]))
			d->windows[d->num_windows++].plane = ids[i];
		else
			d->other[d->num_other++] = ids[i];
	}
	if (!d->num_windows)
		return -ENODEV;

#define PLANE_PROP(name) \
	find_prop(d->fd, id, DRM_MODE_OBJECT_PLANE, name, NULL)
	for (i = 0; i < d->num_windows; i++) {
		id = d->windows[i].plane;
		d->windows[i].encoding = PLANE_PROP("COLOR_ENCODING");
		d->windows[i].range = PLANE_PROP("COLOR_RANGE");
	}
	id = d->windows[0].plane;
	d->props.fb = PLANE_PROP("FB_ID");
	d->props.crtc = PLANE_PROP("CRTC_ID");
	for (i = 0; i < 4; i++) {
		d->props.src[i] = PLANE_PROP(src[i]);
		d->props.dst[i] = PLANE_PROP(dst[i]);
		ok = ok && d->props.src[i] && d->props.dst[i];
	}
#undef PLANE_PROP
	d->props.crtc_active = find_prop(d->fd, d->crtc, DRM_MODE_OBJECT_CRTC,
					 "ACTIVE", NULL);
	d->props.crtc_mode = find_prop(d->fd, d->crtc, DRM_MODE_OBJECT_CRTC,
				       "MODE_ID", NULL);
	d->props.connector_crtc = find_prop(d->fd, d->connector,
					    DRM_MODE_OBJECT_CONNECTOR,
					    "CRTC_ID", NULL);

	return ok && d->props.fb && d->props.crtc && d->props.crtc_active &&
	       d->props.crtc_mode && d->props.connector_crtc ? 0 : -ENODEV;
}

static int open_card(void)
{
	static const char * const paths[] = { "/dev/dri/card0",
					      "/dev/dri/card1" };
	struct drm_set_client_cap planes = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
	struct drm_set_client_cap atomic = { DRM_CLIENT_CAP_ATOMIC, 1 };
	unsigned int i;
	int fd, ret = -ENODEV;

	for (i = 0; i < ARRAY_SIZE(paths); i++) {
		fd = open(paths[i], O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			ret = errno == ENOENT ? ret : -errno;
			continue;
		}
		ret = drm_io(fd, DRM_IOCTL_SET_CLIENT_CAP, &planes);
		if (!ret)
			ret = drm_io(fd, DRM_IOCTL_SET_CLIENT_CAP, &atomic);
		if (!ret)
			return fd;
		close(fd);
	}

	return ret;
}

int a1_display_open(struct a1_display **out, enum a1_output output,
		    uint32_t width, uint32_t height)
{
	struct a1_display *d = calloc(1, sizeof(*d));
	int ret;

	if (!d)
		return -ENOMEM;
	d->fd = open_card();
	if (d->fd < 0) {
		ret = d->fd;
		free(d);
		return ret;
	}
	ret = find_output(d, output, width, height);
	if (!ret)
		ret = find_planes(d);
	if (!ret)
		ret = a1_display_commit(d);
	if (ret) {
		a1_display_close(d);
		return ret;
	}
	*out = d;

	return 0;
}

static void remove_fb(struct a1_display *d, uint32_t *fb)
{
	if (*fb)
		drm_io(d->fd, DRM_IOCTL_MODE_RMFB, fb);
	*fb = 0;
}

/* closing the device gives the screen back to the console */
void a1_display_close(struct a1_display *d)
{
	unsigned int i;

	if (!d)
		return;
	close(d->fd);
	for (i = 0; i < d->num_windows; i++) {
		a1_frame_put(d->windows[i].next);
		a1_frame_put(d->windows[i].shown);
	}
	free(d);
}

void a1_display_size(const struct a1_display *d, uint32_t *width,
		     uint32_t *height)
{
	*width = d->width;
	*height = d->height;
}

static int import_frame(struct a1_display *d, const struct a1_frame *frame,
			uint32_t *fb)
{
	struct drm_prime_handle prime = { .fd = frame->fd };
	struct drm_gem_close gem = { 0 };
	struct drm_mode_fb_cmd2 cmd = {
		.width = ALIGN(frame->x + frame->width, 2),
		.height = frame->lines, .pixel_format = DRM_FORMAT_NV12,
		.pitches = { frame->stride, frame->stride },
		.offsets = { 0, frame->stride * frame->lines },
	};
	int ret;

	ret = drm_io(d->fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime);
	if (ret)
		return ret;
	cmd.handles[0] = cmd.handles[1] = prime.handle;
	ret = drm_io(d->fd, DRM_IOCTL_MODE_ADDFB2, &cmd);
	*fb = cmd.fb_id;
	/* the framebuffer keeps the memory */
	gem.handle = prime.handle;
	drm_io(d->fd, DRM_IOCTL_GEM_CLOSE, &gem);

	return ret;
}

/* forget what was asked for since the last commit */
static void window_revert(struct a1_display *d, struct window *w)
{
	if (!w->changed)
		return;
	a1_frame_put(w->next);
	remove_fb(d, &w->next_fb);
	w->next = NULL;
	w->changed = false;
}

int a1_display_set(struct a1_display *d, unsigned int window,
		   struct a1_frame *frame, uint32_t x, uint32_t y)
{
	struct window *w;
	uint32_t fb = 0;
	int ret;

	if (window >= d->num_windows)
		return -EINVAL;
	if (frame && (frame->format != A1_NV12 || (x | y) & 1 ||
		      x >= d->width || y >= d->height ||
		      frame->x & 7 || frame->y & 1))
		return -EINVAL;
	if (frame) {
		ret = import_frame(d, frame, &fb);
		if (ret)
			return ret;
		a1_frame_ref(frame);
	}
	w = &d->windows[window];
	window_revert(d, w);
	w->next = frame;
	w->next_fb = fb;
	w->x = x;
	w->y = y;
	w->changed = true;

	return 0;
}

static void req_colors(struct request *r, const struct window *w,
		       uint32_t colors)
{
	if (w->encoding)
		req_add(r, w->plane, w->encoding,
			colors & A1_FRAME_BT601 ? COLOR_BT601 : COLOR_BT709);
	if (w->range)
		req_add(r, w->plane, w->range,
			colors & A1_FRAME_FULL_RANGE ? COLOR_FULL :
						       COLOR_LIMITED);
}

/* the layer converts all windows alike: as the lowest one needs it */
static uint32_t pick_colors(const struct a1_display *d)
{
	const struct a1_frame *f;
	unsigned int i;

	for (i = 0; i < d->num_windows; i++) {
		f = d->windows[i].changed ? d->windows[i].next :
					    d->windows[i].shown;
		if (f)
			return f->flags & (A1_FRAME_BT601 | A1_FRAME_FULL_RANGE);
	}

	return d->colors;
}

static void req_window(struct a1_display *d, struct request *r,
		       const struct window *w, uint32_t colors)
{
	const struct a1_frame *f = w->next;
	uint32_t p = w->plane, width, height;

	req_add(r, p, d->props.fb, w->next_fb);
	req_add(r, p, d->props.crtc, f ? d->crtc : 0);
	if (!f)
		return;
	width = MIN(f->width, d->width - w->x) & ~1;
	height = MIN(f->height, d->height - w->y) & ~1;
	req_add(r, p, d->props.src[0], (uint64_t)f->x << 16);
	req_add(r, p, d->props.src[1], (uint64_t)f->y << 16);
	req_add(r, p, d->props.src[2], (uint64_t)width << 16);
	req_add(r, p, d->props.src[3], (uint64_t)height << 16);
	req_add(r, p, d->props.dst[0], w->x);
	req_add(r, p, d->props.dst[1], w->y);
	req_add(r, p, d->props.dst[2], width);
	req_add(r, p, d->props.dst[3], height);
	req_colors(r, w, colors);
}

int a1_display_commit(struct a1_display *d)
{
	struct request r = { .num = 0 };
	uint32_t colors = pick_colors(d);
	unsigned int i;
	int ret;

	if (!d->active) {
		req_add(&r, d->crtc, d->props.crtc_active, 1);
		req_add(&r, d->crtc, d->props.crtc_mode, d->mode_blob);
		req_add(&r, d->connector, d->props.connector_crtc, d->crtc);
		for (i = 0; i < d->num_other; i++) {
			req_add(&r, d->other[i], d->props.fb, 0);
			req_add(&r, d->other[i], d->props.crtc, 0);
		}
	}
	for (i = 0; i < d->num_windows; i++)
		if (d->windows[i].changed || !d->active)
			req_window(d, &r, &d->windows[i], colors);
		else if (d->windows[i].shown && colors != d->colors)
			req_colors(&r, &d->windows[i], colors);
	if (!r.num_objs)
		return 0;
	ret = req_commit(d, &r, d->active ? 0 : DRM_MODE_ATOMIC_ALLOW_MODESET);
	for (i = 0; i < d->num_windows; i++) {
		struct window *w = &d->windows[i];

		if (!w->changed)
			continue;
		if (ret) {
			window_revert(d, w);
			continue;
		}
		a1_frame_put(w->shown);
		remove_fb(d, &w->shown_fb);
		w->shown = w->next;
		w->shown_fb = w->next_fb;
		w->next = NULL;
		w->next_fb = 0;
		w->changed = false;
	}
	if (!ret) {
		d->active = true;
		d->colors = colors;
	}

	return ret;
}
