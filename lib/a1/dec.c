// SPDX-License-Identifier: MIT
/* From access units to frames: buffers, reference pictures, output order */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "bits.h"
#include "dec.h"

/* zeros after the stream, for what the core reads ahead */
#define STREAM_PAD		4096
#define STREAM_MAX		(8 << 20)
#define STREAM_STEP		(256 << 10)

#define STATUS_ENABLED		(1 << 0)
#define STATUS_READY		(1 << 12)
#define STATUS_ERRORS		(1 << 11 | 1 << 13 | 1 << 14 | 1 << 16 | \
				 1 << 18 | 1 << 19 | STATUS_ENABLED)

/* ---- memory ---- */

static int dec_charge(struct a1_dec *dec, size_t size)
{
	if (dec->config.max_memory &&
	    dec->memory + size > dec->config.max_memory)
		return -ENOMEM;
	dec->memory += size;

	return 0;
}

static void vc_buf_free(struct a1_dec *dec, struct vc_buf *buf)
{
	if (!buf->size)
		return;
	if (buf->map)
		munmap(buf->map, buf->size);
	dev_vc_unmap(dec->vc, buf->addr);
	close(buf->fd);
	dec->memory -= buf->size;
	memset(buf, 0, sizeof(*buf));
}

static int vc_buf_map(struct a1_dec *dec, int fd, uint32_t size, uint32_t *addr)
{
	uint32_t mapped;
	int ret = dev_vc_map(dec->vc, fd, addr, &mapped);

	if (ret)
		return ret;
	if (mapped < size) {
		dev_vc_unmap(dec->vc, *addr);
		return -EINVAL;
	}

	return 0;
}

static int vc_buf_alloc(struct a1_dec *dec, struct vc_buf *buf, uint32_t size,
			bool cpu)
{
	uint8_t *map = NULL;
	int fd, ret;

	size = ALIGN(size, 4096u);
	ret = dec_charge(dec, size);
	if (ret)
		return ret;
	fd = dev_heap_alloc(size);
	if (fd < 0) {
		dec->memory -= size;
		return fd;
	}
	if (cpu) {
		map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
			   0);
		if (map == MAP_FAILED) {
			ret = -errno;
			goto err;
		}
	}
	ret = vc_buf_map(dec, fd, size, &buf->addr);
	if (ret)
		goto err;
	buf->fd = fd;
	buf->size = size;
	buf->map = map;

	return 0;

err:
	if (cpu && map != MAP_FAILED)
		munmap(map, size);
	close(fd);
	dec->memory -= size;
	return ret;
}

static int dec_attach(void *owner, struct frame *frame)
{
	struct a1_dec *dec = owner;
	int ret = dec_charge(dec, frame->pub.size);

	if (ret)
		return ret;
	ret = vc_buf_map(dec, frame->pub.fd, frame->pub.size, &frame->addr);
	if (ret)
		dec->memory -= frame->pub.size;

	return ret;
}

static void dec_detach(void *owner, struct frame *frame)
{
	struct a1_dec *dec = owner;

	dev_vc_unmap(dec->vc, frame->addr);
	dec->memory -= frame->pub.size;
}

/* ---- the picture buffer ---- */

static void dec_queue(struct a1_dec *dec, struct frame *frame)
{
	unsigned int tail = (dec->queue_head + dec->queue_len) % QUEUE_MAX;

	if (dec->queue_len == QUEUE_MAX) {
		a1_frame_put(&frame->pub);
		return;
	}
	dec->queue[tail] = frame;
	dec->queue_len++;
}

static void dpb_remove(struct a1_dec *dec, unsigned int i)
{
	struct picture *pic = &dec->dpb[i];

	if (pic->surface)
		pic->surface->used = false;
	if (pic->frame)
		a1_frame_put(&pic->frame->pub);
	dec->num_pics--;
	memmove(pic, pic + 1, (dec->num_pics - i) * sizeof(*pic));
}

static void dpb_clean(struct a1_dec *dec)
{
	unsigned int i = 0;

	while (i < dec->num_pics) {
		if (dec->dpb[i].ref == REF_NONE && !dec->dpb[i].output)
			dpb_remove(dec, i);
		else
			i++;
	}
}

static unsigned int dpb_waiting(const struct a1_dec *dec, bool *late)
{
	unsigned int i, n = 0;

	*late = false;
	for (i = 0; i < dec->num_pics; i++) {
		if (!dec->dpb[i].output)
			continue;
		n++;
		if (dec->max_latency && dec->dpb[i].latency >= dec->max_latency)
			*late = true;
	}

	return n;
}

static bool dpb_output(struct a1_dec *dec)
{
	struct picture *pic = NULL;
	unsigned int i;

	for (i = 0; i < dec->num_pics; i++)
		if (dec->dpb[i].output && (!pic || dec->dpb[i].poc < pic->poc))
			pic = &dec->dpb[i];
	if (!pic)
		return false;
	dec_queue(dec, pic->frame);
	pic->frame = NULL;
	pic->output = false;

	return true;
}

/* let pictures out until at most `room` are left in the buffer */
static void dpb_bump(struct a1_dec *dec, unsigned int room)
{
	unsigned int reorder = dec->config.flags & A1_DEC_LOW_DELAY ?
			       0 : dec->num_reorder;
	bool late;

	for (;;) {
		dpb_clean(dec);
		if (dpb_waiting(dec, &late) <= reorder && !late &&
		    dec->num_pics <= room)
			return;
		if (!dpb_output(dec))
			return;
	}
}

static void dpb_flush(struct a1_dec *dec)
{
	unsigned int i;

	while (dpb_output(dec))
		;
	for (i = 0; i < dec->num_pics; i++)
		dec->dpb[i].ref = REF_NONE;
	dpb_clean(dec);
}

/* a stream that marks more references than it may loses the oldest */
static void dpb_make_room(struct a1_dec *dec)
{
	dpb_bump(dec, dec->dpb_size);
	while (dec->num_pics > dec->dpb_size)
		dpb_remove(dec, 0);
}

static void dpb_add(struct a1_dec *dec, const struct picture *pic)
{
	unsigned int i;

	for (i = 0; i < dec->num_pics && pic->output; i++)
		if (dec->dpb[i].poc > pic->poc)
			dec->dpb[i].latency++;
	dec->dpb[dec->num_pics++] = *pic;
	dpb_make_room(dec);
}

/* ---- the sequence ---- */

static void dec_free_surfaces(struct a1_dec *dec)
{
	unsigned int i;

	for (i = 0; i < SURFACES; i++)
		vc_buf_free(dec, &dec->surfaces[i].buf);
}

/* every reference to the old surfaces has to be gone */
static int dec_set_size(struct a1_dec *dec, uint32_t width, uint32_t height)
{
	struct layout layout = { 0 };

	if (dec->x + dec->width > dec->config.max_width ||
	    dec->y + dec->height > dec->config.max_height ||
	    width > ALIGN(dec->config.max_width, 64) ||
	    height > ALIGN(dec->config.max_height, 64) ||
	    dec->width < FRAME_MIN || dec->height < FRAME_MIN)
		return -EOPNOTSUPP;
	dec->coded_width = width;
	dec->coded_height = height;
	if (dec->config.codec == A1_H264)
		vc_layout_h264(&layout, width, height);
	else
		vc_layout_h265(&layout, width, height);
	if (layout.size != dec->layout.size)
		dec_free_surfaces(dec);
	dec->layout = layout;

	return 0;
}

static struct surface *dec_get_surface(struct a1_dec *dec, int *err)
{
	struct surface *s = NULL;
	unsigned int i;

	for (i = 0; i < SURFACES; i++) {
		if (dec->surfaces[i].used)
			continue;
		if (!s || dec->surfaces[i].buf.size > s->buf.size)
			s = &dec->surfaces[i];
	}
	if (!s) {
		*err = -ENOBUFS;
		return NULL;
	}
	if (!s->buf.size) {
		*err = vc_buf_alloc(dec, &s->buf, dec->layout.size, false);
		if (*err)
			return NULL;
	}
	s->used = true;

	return s;
}

/* ---- the stream buffer ---- */

static int stream_reserve(struct a1_dec *dec, size_t size)
{
	if (size > STREAM_MAX)
		return -EOPNOTSUPP;
	size += STREAM_PAD + PARAMS_MAX;
	if (size <= dec->stream.size)
		return 0;
	vc_buf_free(dec, &dec->stream);

	return vc_buf_alloc(dec, &dec->stream, ALIGN(size, STREAM_STEP), true);
}

static size_t put_nal(uint8_t *p, const uint8_t *nal, size_t len)
{
	p[0] = 0;
	p[1] = 0;
	p[2] = 1;
	memcpy(p + 3, nal, len);

	return 3 + len;
}

/* fits: the input has a start code in front of each NAL unit as well */
static void stream_add(struct a1_dec *dec, const uint8_t *nal, size_t len)
{
	if (!dec->stream_open) {
		dev_sync(dec->stream.fd, true, DEV_WRITE);
		dec->stream_open = true;
	}
	dec->stream_len += put_nal(dec->stream.map + dec->stream_len, nal, len);
}

/* without room for all of them the oldest go */
static void params_add(struct a1_dec *dec, const uint8_t *nal, size_t len)
{
	size_t pos, drop;
	const uint8_t *next;

	if (len + 3 > PARAMS_MAX)
		return;
	while (dec->params_len + len + 3 > PARAMS_MAX) {
		pos = 3;
		drop = nal_next(dec->params, dec->params_len, &pos, &next,
				&(size_t){ 0 }) ?
		       (size_t)(next - dec->params) - 3 : dec->params_len;
		dec->params_len -= drop;
		memmove(dec->params, dec->params + drop, dec->params_len);
	}
	dec->params_len += put_nal(dec->params + dec->params_len, nal, len);
}

/*
 * The core gets the slices only, from the start of the buffer. QEMU's model
 * parses the stream by itself and looks for the parameter sets in front of
 * them, which is the end of the buffer as that is a ring.
 */
static void stream_close(struct a1_dec *dec)
{
	uint8_t *end = dec->stream.map + dec->stream.size;

	if (!dec->stream_open)
		return;
	memset(dec->stream.map + dec->stream_len, 0, 64);
	memset(end - PARAMS_MAX, 0, PARAMS_MAX);
	memcpy(end - dec->params_len, dec->params, dec->params_len);
	dev_sync(dec->stream.fd, false, DEV_WRITE);
	dec->stream_open = false;
}

/* ---- running a picture ---- */

static void job_add_ref(struct job *job, const struct picture *pic)
{
	unsigned int i = job->num_refs;

	if (i == DPB_MAX)
		return;
	if (pic->surface)
		job->refs[i].surface = pic->surface->buf.addr;
	job->refs[i].poc = pic->poc;
	job->refs[i].poc_top = pic->poc_top;
	job->refs[i].poc_bottom = pic->poc_bottom;
	job->refs[i].long_term = pic->ref == REF_LONG;
	job->refs[i].number = pic->ref == REF_LONG ? pic->long_idx :
						    pic->frame_num;
	/* a gap that the encoder announced is nothing to worry about */
	if (!pic->surface && !pic->skipped)
		job->missing = true;
	job->num_refs++;
}

static int dec_get_edges(struct a1_dec *dec, uint32_t size)
{
	if (size <= dec->edges.size)
		return 0;
	vc_buf_free(dec, &dec->edges);

	return vc_buf_alloc(dec, &dec->edges, size, false);
}

static int dec_run(struct a1_dec *dec, struct job *job, struct picture *pic,
		   const struct h265_pps *pps, bool key)
{
	uint32_t stand_in = 0;
	struct a1_frame *pub;
	unsigned int i;
	int ret = 0;

	if (!dec->tables.size) {
		ret = vc_buf_alloc(dec, &dec->tables, TABLES_SIZE, true);
		if (ret)
			return ret;
	}
	if (pps && pps->num_cols > 1) {
		ret = dec_get_edges(dec, vc_edges_size(dec->coded_height,
						       pps->num_cols));
		if (ret)
			return ret;
	}
	pic->surface = dec_get_surface(dec, &ret);
	if (!pic->surface)
		return ret;
	/* all lines: the core goes wrong if the bottom is cut off */
	ret = pool_get(dec->pool, A1_NV12, dec->x + dec->width,
		       dec->coded_height, &pic->frame);
	if (ret) {
		pic->surface->used = false;
		return ret;
	}
	pub = &pic->frame->pub;
	pub->x = dec->x;
	pub->y = dec->y;
	pub->width = dec->width;
	pub->height = dec->height;
	pub->pts = dec->pts;
	pub->flags = dec->color_flags | (key ? A1_FRAME_KEY : 0);

	/* a picture that never came is predicted from another one */
	for (i = 0; i < job->num_refs; i++)
		if (job->refs[i].surface)
			stand_in = job->refs[i].surface;
	if (!stand_in)
		stand_in = pic->surface->buf.addr;
	for (i = 0; i < job->num_refs; i++)
		if (!job->refs[i].surface)
			job->refs[i].surface = stand_in;
	dec->pending_damaged |= job->missing;

	job->poc = pic->poc;
	job->poc_top = pic->poc_top;
	job->surface = pic->surface->buf.addr;
	job->stream = dec->stream.addr;
	job->stream_size = dec->stream.size;
	job->stream_len = dec->stream_len;
	job->tables = dec->tables.addr;
	job->edges = dec->edges.addr;
	job->out = pic->frame->addr;
	job->out_width = dec->x + dec->width;
	job->out_height = dec->coded_height;
	job->out_stride = pub->stride;
	if (pps)
		vc_setup_h265(dec, job, pps);
	else
		vc_setup_h264(dec, job);

	stream_close(dec);
	ret = dev_vc_run(dec->vc, dec->regs);
	dec->params_len = 0;
	if (ret < 0 || !(ret & STATUS_READY) || ret & STATUS_ERRORS)
		dec->pending_damaged = true;
	if (dec->pending_damaged)
		pub->flags |= A1_FRAME_DAMAGED;

	return ret < 0 ? ret : 0;
}

/* ---- H.264 ---- */

static int h264_begin_sequence(struct a1_dec *dec, const struct h264_sps *sps)
{
	int ret;

	dpb_flush(dec);
	dec->started = false;
	memcpy(&dec->h264_sps, sps, sizeof(*sps));
	dec->x = sps->x;
	dec->y = sps->y;
	dec->width = sps->width;
	dec->height = sps->height;
	dec->color_flags = (sps->bt601 ? A1_FRAME_BT601 : 0) |
			   (sps->full_range ? A1_FRAME_FULL_RANGE : 0);
	dec->dpb_size = sps->dpb_size;
	dec->num_reorder = sps->num_reorder;
	dec->max_latency = 0;
	ret = dec_set_size(dec, sps->width_mbs * 16, sps->height_mbs * 16);
	if (ret)
		return ret;
	dec->started = true;

	return 0;
}

/* 8.2.1; the arithmetic of a broken stream may wrap */
static int32_t h264_poc(struct a1_dec *dec, const struct h264_slice *s,
			int32_t *poc_top, int32_t *poc_bottom)
{
	const struct h264_sps *sps = &dec->h264_sps;
	bool idr = s->nal_type == H264_NAL_IDR;
	uint32_t max_frame_num = 1 << sps->log2_max_frame_num;
	uint32_t top, bottom, offset = 0, num, i, cycle = 0;

	if (sps->poc_type == 0) {
		uint32_t max_lsb = 1 << sps->log2_max_poc_lsb;
		uint32_t msb;

		if (idr) {
			dec->prev_poc_msb = 0;
			dec->prev_poc_lsb = 0;
		}
		msb = dec->prev_poc_msb;
		if (s->poc_lsb < dec->prev_poc_lsb &&
		    dec->prev_poc_lsb - s->poc_lsb >= max_lsb / 2)
			msb += max_lsb;
		else if (s->poc_lsb > dec->prev_poc_lsb &&
			 s->poc_lsb - dec->prev_poc_lsb > max_lsb / 2)
			msb -= max_lsb;
		top = msb + s->poc_lsb;
		bottom = top + s->delta_poc_bottom;
		if (s->ref_idc) {
			dec->prev_poc_msb = msb;
			dec->prev_poc_lsb = s->poc_lsb;
		}
		*poc_top = top;
		*poc_bottom = bottom;
		return MIN(*poc_top, *poc_bottom);
	}

	if (!idr) {
		offset = dec->prev_mmco5 ? 0 : dec->prev_frame_num_offset;
		if (dec->prev_frame_num > s->frame_num)
			offset += max_frame_num;
	}
	dec->prev_frame_num_offset = offset;
	num = offset + s->frame_num;

	if (sps->poc_type == 2) {
		top = idr ? 0 : 2 * num - !s->ref_idc;
		*poc_top = top;
		*poc_bottom = top;
		return top;
	}

	top = 0;
	if (!sps->num_ref_frames_in_cycle)
		num = 0;
	if (!s->ref_idc && num)
		num--;
	if (num) {
		for (i = 0; i < sps->num_ref_frames_in_cycle; i++)
			cycle += sps->offset_for_ref_frame[i];
		top = (num - 1) / sps->num_ref_frames_in_cycle * cycle;
		for (i = 0; i <= (num - 1) % sps->num_ref_frames_in_cycle; i++)
			top += sps->offset_for_ref_frame[i];
	}
	if (!s->ref_idc)
		top += sps->offset_for_non_ref_pic;
	top += s->delta_poc[0];
	bottom = top + sps->offset_for_top_to_bottom + s->delta_poc[1];
	*poc_top = top;
	*poc_bottom = bottom;

	return MIN(*poc_top, *poc_bottom);
}

static void h264_wrap_frame_nums(struct a1_dec *dec, uint32_t frame_num)
{
	unsigned int i;

	for (i = 0; i < dec->num_pics; i++) {
		struct picture *pic = &dec->dpb[i];

		pic->frame_num_wrap = pic->frame_num;
		if (pic->frame_num > frame_num)
			pic->frame_num_wrap -=
				1 << dec->h264_sps.log2_max_frame_num;
	}
}

/* 8.2.5.3 */
static void h264_sliding_window(struct a1_dec *dec, uint32_t frame_num)
{
	unsigned int max = MAX(dec->h264_sps.max_num_ref_frames, 1);
	struct picture *oldest;
	unsigned int i, num;

	h264_wrap_frame_nums(dec, frame_num);
	for (;;) {
		oldest = NULL;
		num = 0;
		for (i = 0; i < dec->num_pics; i++) {
			struct picture *pic = &dec->dpb[i];

			if (pic->ref == REF_NONE)
				continue;
			num++;
			if (pic->ref == REF_SHORT &&
			    (!oldest || pic->frame_num_wrap <
					oldest->frame_num_wrap))
				oldest = pic;
		}
		if (num < max || !oldest)
			return;
		oldest->ref = REF_NONE;
	}
}

/* 8.2.5.2: pictures that were left out, or lost */
static void h264_fill_gap(struct a1_dec *dec, const struct h264_slice *s)
{
	uint32_t mask = (1 << dec->h264_sps.log2_max_frame_num) - 1;
	uint32_t missing = (s->frame_num - dec->prev_ref_frame_num - 1) & mask;
	uint32_t num = MIN(missing, dec->h264_sps.max_num_ref_frames);
	struct picture pic = {
		.ref = REF_SHORT, .poc = INT32_MIN,
		.skipped = dec->h264_sps.gaps_allowed,
	};

	if (s->frame_num == dec->prev_ref_frame_num)
		return;
	for (; num; num--) {
		pic.frame_num = (s->frame_num - num) & mask;
		h264_sliding_window(dec, pic.frame_num);
		dpb_add(dec, &pic);
	}
	if (missing) {
		uint32_t last = (s->frame_num - 1) & mask;

		if (last < dec->prev_frame_num)
			dec->prev_frame_num_offset =
				(uint32_t)dec->prev_frame_num_offset + mask + 1;
		dec->prev_frame_num = last;
		dec->prev_ref_frame_num = last;
	}
}

static struct picture *h264_find_short(struct a1_dec *dec, int32_t num)
{
	unsigned int i;

	for (i = 0; i < dec->num_pics; i++)
		if (dec->dpb[i].ref == REF_SHORT &&
		    dec->dpb[i].frame_num_wrap == num)
			return &dec->dpb[i];

	return NULL;
}

static void h264_drop_long(struct a1_dec *dec, unsigned int from,
			   unsigned int to)
{
	unsigned int i;

	for (i = 0; i < dec->num_pics; i++)
		if (dec->dpb[i].ref == REF_LONG &&
		    dec->dpb[i].long_idx >= from && dec->dpb[i].long_idx <= to)
			dec->dpb[i].ref = REF_NONE;
}

/* 8.2.5.4 */
static void h264_adaptive_marking(struct a1_dec *dec, struct picture *cur)
{
	const struct h264_slice *s = &dec->h264_slice;
	struct picture *pic;
	unsigned int i, k;

	h264_wrap_frame_nums(dec, s->frame_num);
	for (i = 0; i < s->num_mmco; i++) {
		const struct h264_mmco *m = &s->mmco[i];

		switch (m->op) {
		case 1:
		case 3:
			pic = h264_find_short(dec, (int32_t)s->frame_num -
						   (int32_t)m->pic_num - 1);
			if (!pic)
				break;
			pic->ref = REF_NONE;
			if (m->op == 1)
				break;
			h264_drop_long(dec, m->long_idx, m->long_idx);
			pic->ref = REF_LONG;
			pic->long_idx = m->long_idx;
			break;
		case 2:
			if (m->pic_num < DPB_MAX)
				h264_drop_long(dec, m->pic_num, m->pic_num);
			break;
		case 4:
			h264_drop_long(dec, m->long_idx, UINT_MAX);
			break;
		case 5:
			for (k = 0; k < dec->num_pics; k++)
				dec->dpb[k].ref = REF_NONE;
			dec->prev_mmco5 = true;
			break;
		case 6:
			h264_drop_long(dec, m->long_idx, m->long_idx);
			cur->ref = REF_LONG;
			cur->long_idx = m->long_idx;
			break;
		}
	}
}

/* the first slice of a picture: may it be decoded? */
static int h264_begin(struct a1_dec *dec)
{
	const struct h264_slice *s = &dec->h264_slice;
	const struct h264_sps *sps =
		dec->h264.sps[dec->h264.pps[s->pps_id].sps_id];
	bool idr = s->nal_type == H264_NAL_IDR, same;
	int ret;

	same = !memcmp(sps, &dec->h264_sps, sizeof(*sps));
	if (dec->started && !same && !idr)
		dec->started = false;
	if (idr) {
		if (!dec->started || !same) {
			ret = h264_begin_sequence(dec, sps);
			if (ret)
				return ret;
		}
		dec->first_poc = INT32_MIN;
	} else if (!dec->started) {
		if (s->type != 2 || !s->ref_idc)
			return -EAGAIN;
		ret = h264_begin_sequence(dec, sps);
		if (ret)
			return ret;
		dec->prev_poc_msb = 0;
		dec->prev_poc_lsb = 0;
		dec->prev_frame_num = s->frame_num;
		dec->prev_ref_frame_num = s->frame_num;
		dec->prev_frame_num_offset = 0;
		dec->prev_mmco5 = false;
		dec->first_poc = INT32_MAX;
	}

	return 0;
}

static bool h264_before(const struct picture *a, const struct picture *b)
{
	if (a->ref != b->ref)
		return a->ref == REF_SHORT;

	return a->ref == REF_SHORT ? a->frame_num_wrap > b->frame_num_wrap :
				     a->long_idx < b->long_idx;
}

/* 8.2.4.2.1: all references as in the initial list of a P picture */
static unsigned int h264_list_refs(struct a1_dec *dec,
				   const struct h264_slice *s,
				   const struct picture *refs[DPB_MAX])
{
	unsigned int i, k, num = 0;

	h264_wrap_frame_nums(dec, s->frame_num);
	for (i = 0; i < dec->num_pics && num < DPB_MAX; i++) {
		const struct picture *pic = &dec->dpb[i];

		if (pic->ref == REF_NONE)
			continue;
		for (k = num++; k && h264_before(pic, refs[k - 1]); k--)
			refs[k] = refs[k - 1];
		refs[k] = pic;
	}

	return num;
}

/* 8.2.4.2.3: one side of the current picture, the nearest first */
static unsigned int h264_list_side(const struct picture *refs[DPB_MAX],
				   unsigned int num_refs, int32_t poc,
				   bool after, uint8_t *list)
{
	unsigned int i, k, num = 0;

	for (i = 0; i < num_refs; i++) {
		/* a picture that was skipped has no order count */
		if (refs[i]->ref != REF_SHORT || refs[i]->poc == INT32_MIN ||
		    (refs[i]->poc > poc) != after)
			continue;
		for (k = num++; k; k--) {
			int32_t other = refs[list[k - 1]]->poc;

			if (after ? refs[i]->poc >= other :
				    refs[i]->poc <= other)
				break;
			list[k] = list[k - 1];
		}
		list[k] = i;
	}

	return num;
}

static void h264_list_b(struct job *job, const struct picture *refs[DPB_MAX],
			int32_t poc)
{
	uint8_t *l0 = job->init_b[0], *l1 = job->init_b[1], tmp;
	unsigned int i, num, side;

	num = h264_list_side(refs, job->num_refs, poc, false, l0);
	num += h264_list_side(refs, job->num_refs, poc, true, l0 + num);
	side = h264_list_side(refs, job->num_refs, poc, true, l1);
	h264_list_side(refs, job->num_refs, poc, false, l1 + side);
	for (i = 0; i < job->num_refs; i++) {
		if (refs[i]->ref != REF_LONG)
			continue;
		l0[num] = i;
		l1[num++] = i;
	}
	if (num > 1 && !memcmp(l0, l1, num)) {
		tmp = l1[0];
		l1[0] = l1[1];
		l1[1] = tmp;
	}
	job->num_init_b = num;
}

static int h264_finish(struct a1_dec *dec)
{
	const struct h264_slice *s = &dec->h264_slice;
	bool idr = s->nal_type == H264_NAL_IDR, key = idr;
	struct picture cur = { .output = true, .frame_num = s->frame_num };
	const struct picture *refs[DPB_MAX];
	struct job job = { 0 };
	unsigned int i, num;
	int ret;

	if (idr)
		dpb_flush(dec);
	else
		h264_fill_gap(dec, s);
	cur.poc = h264_poc(dec, s, &cur.poc_top, &cur.poc_bottom);
	dec->prev_mmco5 = false;
	dec->prev_frame_num = s->frame_num;
	if (s->ref_idc)
		dec->prev_ref_frame_num = s->frame_num;
	if (dec->first_poc == INT32_MAX) {
		dec->first_poc = cur.poc;
		key = true;
	}
	if (cur.poc < dec->first_poc)
		return 0;

	num = h264_list_refs(dec, s, refs);
	for (i = 0; i < num; i++)
		job_add_ref(&job, refs[i]);
	h264_list_b(&job, refs, cur.poc);
	if (!job.num_refs && s->type != 2)
		dec->pending_damaged = true;

	ret = dec_run(dec, &job, &cur, NULL, key);
	if (!cur.frame)
		return ret;

	if (s->ref_idc) {
		cur.ref = REF_SHORT;
		if (idr && s->long_term_reference)
			cur.ref = REF_LONG;
		else if (!idr && s->adaptive_marking)
			h264_adaptive_marking(dec, &cur);
		else if (!idr)
			h264_sliding_window(dec, s->frame_num);
	}
	if (dec->prev_mmco5) {
		while (dpb_output(dec))
			;
		cur.poc_top = (uint32_t)cur.poc_top - (uint32_t)cur.poc;
		cur.poc_bottom = (uint32_t)cur.poc_bottom - (uint32_t)cur.poc;
		cur.poc = 0;
		cur.frame_num = 0;
		dec->prev_frame_num = 0;
		dec->prev_ref_frame_num = 0;
		dec->prev_frame_num_offset = 0;
		dec->prev_poc_msb = 0;
		dec->prev_poc_lsb = cur.poc_top;
		dec->first_poc = INT32_MIN;
	}
	dpb_clean(dec);
	dpb_add(dec, &cur);

	return ret;
}

/* ---- H.265 ---- */

static int h265_begin_sequence(struct a1_dec *dec, const struct h265_sps *sps)
{
	int ret;

	dec->started = false;
	memcpy(&dec->h265_sps, sps, sizeof(*sps));
	dec->x = sps->crop_x;
	dec->y = sps->crop_y;
	dec->width = sps->crop_width;
	dec->height = sps->crop_height;
	dec->color_flags = (sps->bt601 ? A1_FRAME_BT601 : 0) |
			   (sps->full_range ? A1_FRAME_FULL_RANGE : 0);
	dec->dpb_size = sps->dpb_size;
	dec->num_reorder = sps->num_reorder;
	dec->max_latency = sps->max_latency;
	ret = dec_set_size(dec, sps->width, sps->height);
	if (ret)
		return ret;
	dec->started = true;

	return 0;
}

static int h265_begin(struct a1_dec *dec)
{
	const struct h265_slice *s = &dec->h265_slice;
	const struct h265_pps *pps = dec->h265.pps[s->pps_id];
	const struct h265_sps *sps = dec->h265.sps[pps->sps_id];
	uint16_t cols[H265_MAX_TILE_COLS], rows[H265_MAX_TILE_ROWS];
	bool irap = h265_is_irap(s->nal_type), same;
	int ret;

	if (pps->cu_qp_delta_depth > sps->log2_ctb - sps->log2_min_cb ||
	    pps->log2_parallel_merge > sps->log2_ctb ||
	    !h265_tile_sizes(sps, pps, cols, rows))
		return -EBADMSG;
	same = !memcmp(sps, &dec->h265_sps, sizeof(*sps));
	if (dec->started && !same && !irap)
		dec->started = false;
	if (!irap)
		return dec->started ? 0 : -EAGAIN;
	if (!dec->started || !same || dec->sequence_ended ||
	    s->nal_type != H265_NAL_CRA) {
		dpb_flush(dec);
		dec->skip_rasl = true;
		if (!dec->started || !same) {
			ret = h265_begin_sequence(dec, sps);
			if (ret)
				return ret;
		}
	} else {
		dec->skip_rasl = false;
	}
	dec->sequence_ended = false;

	return 0;
}

/* 8.3.1 */
static int32_t h265_poc(struct a1_dec *dec, const struct h265_slice *s)
{
	uint32_t max_lsb = 1 << dec->h265_sps.log2_max_poc_lsb;
	uint32_t prev_lsb = dec->prev_tid0_poc & (max_lsb - 1);
	uint32_t msb = dec->prev_tid0_poc - prev_lsb;
	int32_t poc;

	if (h265_is_irap(s->nal_type) && dec->skip_rasl)
		msb = 0;
	else if (s->poc_lsb < prev_lsb && prev_lsb - s->poc_lsb >= max_lsb / 2)
		msb += max_lsb;
	else if (s->poc_lsb > prev_lsb && s->poc_lsb - prev_lsb > max_lsb / 2)
		msb -= max_lsb;
	poc = msb + s->poc_lsb;
	/* neither RASL, RADL nor a sub-layer non-reference picture */
	if (!s->temporal_id && s->nal_type != H265_NAL_RADL_R &&
	    s->nal_type != H265_NAL_RASL_R &&
	    (s->nal_type > 14 || s->nal_type & 1))
		dec->prev_tid0_poc = poc;

	return poc;
}

static struct picture *h265_find(struct a1_dec *dec, uint32_t poc,
				 uint32_t mask)
{
	unsigned int i;

	for (i = 0; i < dec->num_pics; i++)
		if (dec->dpb[i].ref != REF_NONE &&
		    ((uint32_t)dec->dpb[i].poc & mask) == (poc & mask))
			return &dec->dpb[i];

	return NULL;
}

/* 8.3.2: marks the DPB and lists the current references */
static void h265_apply_rps(struct a1_dec *dec, const struct h265_slice *s,
			   int32_t poc, struct job *job)
{
	const struct h265_rps *rps = &s->rps;
	uint32_t lsb = (1 << dec->h265_sps.log2_max_poc_lsb) - 1;
	unsigned int i, num = rps->num_neg + rps->num_pos;
	enum ref ref[DPB_MAX + 1] = { REF_NONE };
	struct picture none = { .ref = REF_LONG };
	struct picture *lt[H265_MAX_REFS], *pic;

	for (i = 0; i < s->num_long_term; i++) {
		uint32_t want = s->lt[i].poc;

		if (s->lt[i].has_msb)
			want += poc;
		pic = h265_find(dec, want, s->lt[i].has_msb ? ~0u : lsb);
		lt[i] = pic;
		if (pic)
			ref[pic - dec->dpb] = REF_LONG;
	}
	for (i = 0; i < num; i++) {
		struct picture gone = { .ref = REF_SHORT };
		bool used = rps->used >> i & 1;

		gone.poc = (uint32_t)poc + rps->delta_poc[i];
		pic = h265_find(dec, gone.poc, ~0u);
		if (pic && pic->ref != REF_SHORT)
			pic = NULL;
		if (pic && ref[pic - dec->dpb] == REF_NONE)
			ref[pic - dec->dpb] = REF_SHORT;
		if (!used)
			continue;
		job_add_ref(job, pic ? pic : &gone);
		if (i < rps->num_neg)
			job->num_before++;
		else
			job->num_after++;
	}
	for (i = 0; i < dec->num_pics; i++)
		dec->dpb[i].ref = ref[i];
	for (i = 0; i < s->num_long_term; i++) {
		if (!s->lt[i].used)
			continue;
		none.poc = poc;
		job_add_ref(job, lt[i] ? lt[i] : &none);
		job->num_long++;
	}
}

static int h265_finish(struct a1_dec *dec)
{
	const struct h265_slice *s = &dec->h265_slice;
	const struct h265_pps *pps = dec->h265.pps[s->pps_id];
	bool irap = h265_is_irap(s->nal_type);
	struct picture cur = { .output = s->output };
	struct job job = { 0 };
	int ret;

	cur.poc = h265_poc(dec, s);
	if (h265_is_rasl(s->nal_type) && dec->skip_rasl)
		return 0;
	h265_apply_rps(dec, s, cur.poc, &job);
	if (!job.num_refs && s->type != 2)
		dec->pending_damaged = true;
	dpb_bump(dec, dec->dpb_size - 1);

	ret = dec_run(dec, &job, &cur, pps, irap);
	if (!cur.frame)
		return ret;
	cur.ref = REF_SHORT;
	if (!cur.output) {
		a1_frame_put(&cur.frame->pub);
		cur.frame = NULL;
	}
	dpb_add(dec, &cur);

	return ret;
}

/* ---- access units ---- */

static int dec_finish_picture(struct a1_dec *dec)
{
	int ret = 0;

	if (dec->pending)
		ret = dec->config.codec == A1_H264 ? h264_finish(dec) :
						     h265_finish(dec);
	dec->pending = false;
	dec->pending_damaged = false;
	stream_close(dec);
	dec->stream_len = 0;

	return ret;
}

static int h264_nal(struct a1_dec *dec, const uint8_t *nal, size_t len)
{
	struct h264_slice slice;
	int ret, err = 0;

	switch (nal[0] & 0x1f) {
	case H264_NAL_SPS:
	case H264_NAL_PPS:
		if (dec->pending)
			err = dec_finish_picture(dec);
		if ((nal[0] & 0x1f) == H264_NAL_SPS)
			ret = h264_parse_sps(&dec->h264, nal, len);
		else
			ret = h264_parse_pps(&dec->h264, nal, len);
		if (ret)
			return ret;
		params_add(dec, nal, len);
		return err;
	case H264_NAL_AUD:
	case H264_NAL_SEI:
	case H264_NAL_END_SEQ:
	case H264_NAL_END_STREAM:
		return dec->pending ? dec_finish_picture(dec) : 0;
	case H264_NAL_PART_A ... H264_NAL_PART_C:
		return -EOPNOTSUPP;
	case H264_NAL_SLICE:
	case H264_NAL_IDR:
		break;
	default:
		return 0;
	}

	ret = h264_parse_slice(&dec->h264, nal, len, &slice);
	if (ret) {
		dec->pending_damaged = true;
		return ret;
	}
	if (slice.redundant_pic_cnt)
		return 0;
	if (dec->pending && !h264_new_picture(&dec->h264_slice, &slice)) {
		if (slice.first_mb <= dec->last_mb) {
			dec->pending_damaged = true;
			return -EBADMSG;
		}
		dec->last_mb = slice.first_mb;
		stream_add(dec, nal, len);
		return 0;
	}
	if (dec->pending)
		err = dec_finish_picture(dec);
	dec->h264_slice = slice;
	ret = h264_begin(dec);
	if (ret)
		return ret == -EAGAIN ? err : ret;
	dec->pending = true;
	dec->pending_damaged = slice.first_mb != 0;
	dec->last_mb = slice.first_mb;
	stream_add(dec, nal, len);

	return err;
}

static int h265_nal(struct a1_dec *dec, const uint8_t *nal, size_t len)
{
	unsigned int type = nal[0] >> 1 & 0x3f;
	struct h265_slice slice;
	int ret, err = 0;

	/* only the base layer */
	if (len < 2 || nal[0] & 1 || nal[1] >> 3)
		return 0;
	if (type >= H265_NAL_VPS && type <= H265_NAL_EOB && dec->pending)
		err = dec_finish_picture(dec);

	switch (type) {
	case H265_NAL_VPS:
	case H265_NAL_SPS:
	case H265_NAL_PPS:
		ret = 0;
		if (type == H265_NAL_SPS)
			ret = h265_parse_sps(&dec->h265, nal, len);
		else if (type == H265_NAL_PPS)
			ret = h265_parse_pps(&dec->h265, nal, len);
		if (ret)
			return ret;
		params_add(dec, nal, len);
		return err;
	case H265_NAL_EOS:
	case H265_NAL_EOB:
		dec->sequence_ended = true;
		return err;
	case 0 ... H265_NAL_RASL_R:
	case H265_NAL_BLA_W_LP ... H265_NAL_CRA:
		break;
	default:
		return err;
	}

	ret = h265_parse_slice(&dec->h265, nal, len, &slice);
	if (ret) {
		dec->pending_damaged = true;
		return ret;
	}
	if (!slice.first) {
		if (!dec->pending)
			return 0;
		if (slice.nal_type != dec->h265_slice.nal_type ||
		    slice.pps_id != dec->h265_slice.pps_id) {
			dec->pending_damaged = true;
			return -EBADMSG;
		}
		stream_add(dec, nal, len);
		return 0;
	}
	if (dec->pending)
		err = dec_finish_picture(dec);
	dec->h265_slice = slice;
	ret = h265_begin(dec);
	if (ret)
		return ret == -EAGAIN ? err : ret;
	dec->pending = true;
	dec->pending_damaged = false;
	stream_add(dec, nal, len);

	return err;
}

int a1_dec_decode(struct a1_dec *dec, const void *data, size_t size,
		  int64_t pts)
{
	const uint8_t *nal;
	unsigned int held, i;
	size_t pos = 0, len;
	int ret, err;

	/* frames the caller has or could take */
	held = pool_in_use(dec->pool);
	for (i = 0; i < dec->num_pics; i++)
		held -= dec->dpb[i].frame != NULL;
	if (held >= dec->config.frames)
		return -EAGAIN;
	ret = stream_reserve(dec, size);
	if (ret)
		return ret;
	dec->pts = pts;
	dec->stream_len = 0;
	while (nal_next(data, size, &pos, &nal, &len)) {
		if (nal[0] & 0x80)
			err = -EBADMSG;
		else if (dec->config.codec == A1_H264)
			err = h264_nal(dec, nal, len);
		else
			err = h265_nal(dec, nal, len);
		if (err && !ret)
			ret = err;
	}
	err = dec_finish_picture(dec);
	if (err && (!ret || ret == -EBADMSG))
		ret = err;

	return ret == -EAGAIN ? -ENOBUFS : ret;
}

void a1_dec_flush(struct a1_dec *dec)
{
	dpb_flush(dec);
	dec->started = false;
	dec->sequence_ended = true;
}

struct a1_frame *a1_dec_get_frame(struct a1_dec *dec)
{
	struct frame *frame;

	if (!dec->queue_len)
		return NULL;
	frame = dec->queue[dec->queue_head];
	dec->queue_head = (dec->queue_head + 1) % QUEUE_MAX;
	dec->queue_len--;

	return &frame->pub;
}

int a1_dec_open(struct a1_dec **out, const struct a1_dec_config *config)
{
	struct a1_dec_config c = *config;
	struct a1_dec *dec;
	int ret;

	if (c.codec != A1_H264 && c.codec != A1_H265)
		return -EINVAL;
	c.max_width = c.max_width ? c.max_width : 4096;
	c.max_height = c.max_height ? c.max_height : 2304;
	c.frames = c.frames ? c.frames : FRAMES_HELD_DEFAULT;
	if (c.max_width > FRAME_MAX || c.max_height > FRAME_MAX ||
	    c.frames > FRAMES_HELD_MAX)
		return -EINVAL;
	dec = calloc(1, sizeof(*dec));
	if (!dec)
		return -ENOMEM;
	dec->config = c;
	dec->pool = pool_create(QUEUE_MAX);
	if (!dec->pool) {
		free(dec);
		return -ENOMEM;
	}
	dec->pool->attach = dec_attach;
	dec->pool->detach = dec_detach;
	dec->pool->owner = dec;
	dec->vc = dev_vc_open();
	ret = dec->vc < 0 ? dec->vc :
			    vc_check_id(dec->vc, c.flags & A1_DEC_ANY_CORE);
	if (ret) {
		if (dec->vc >= 0)
			close(dec->vc);
		pool_destroy(dec->pool);
		free(dec);
		return ret;
	}
	*out = dec;

	return 0;
}

void a1_dec_close(struct a1_dec *dec)
{
	struct a1_frame *frame;
	unsigned int i;

	if (!dec)
		return;
	dpb_flush(dec);
	while ((frame = a1_dec_get_frame(dec)))
		a1_frame_put(frame);
	stream_close(dec);
	dec_free_surfaces(dec);
	vc_buf_free(dec, &dec->stream);
	vc_buf_free(dec, &dec->tables);
	vc_buf_free(dec, &dec->edges);
	pool_destroy(dec->pool);
	close(dec->vc);
	for (i = 0; i < H264_MAX_SPS; i++)
		free(dec->h264.sps[i]);
	for (i = 0; i < H265_MAX_SPS; i++)
		free(dec->h265.sps[i]);
	for (i = 0; i < H265_MAX_PPS; i++)
		free(dec->h265.pps[i]);
	free(dec);
}

/* ---- byte streams ---- */

/* 0: not video, 1: goes in front of a picture, 2: the first slice, 3: another */
static int nal_kind(enum a1_codec codec, const uint8_t *nal, size_t len)
{
	unsigned int type;

	if (codec == A1_H264) {
		type = nal[0] & 0x1f;
		if (type >= H264_NAL_SLICE && type <= H264_NAL_IDR)
			return len > 1 && nal[1] & 0x80 ? 2 : 3;
		return type >= H264_NAL_SEI && type <= H264_NAL_AUD ? 1 : 0;
	}
	type = nal[0] >> 1 & 0x3f;
	if (type < H265_NAL_VPS)
		return len > 2 && nal[2] & 0x80 ? 2 : 3;

	return type <= H265_NAL_AUD || type == 39 ? 1 : 0;
}

size_t a1_au_length(enum a1_codec codec, const void *data, size_t size,
		    bool eof)
{
	const uint8_t *nal, *start = data;
	size_t pos = 0, len, end;
	bool video = false;
	int kind;

	while (nal_next(data, size, &pos, &nal, &len)) {
		/* the NAL unit's type and the flag after it have to be there */
		if (!eof && pos == size && len < 3)
			break;
		kind = nal_kind(codec, nal, len);
		if (video && (kind == 1 || kind == 2)) {
			end = nal - start - 3;
			return end && !start[end - 1] ? end - 1 : end;
		}
		if (kind >= 2)
			video = true;
	}

	return eof ? size : 0;
}
