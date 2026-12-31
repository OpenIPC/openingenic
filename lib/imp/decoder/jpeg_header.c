/* SPDX-License-Identifier: MIT */
/*
 * Header of a JPEG file (ITU-T T.81) for the video unit, which reads only the entropy-coded data itself.
 *
 * The original trusts the file: it reads and writes past every buffer and calls exit() at a marker that it does not
 * know.  Here such a file is an error.
 */
#include <string.h>
#include "jpegd.h"

enum {
	SOF0 = 0xc0, DHT = 0xc4, JPG = 0xc8, DAC = 0xcc, SOF15 = 0xcf, RST0 = 0xd0, RST7 = 0xd7, SOI = 0xd8, EOI = 0xd9,
	SOS = 0xda, DQT = 0xdb, DRI = 0xdd, APP0 = 0xe0, COM = 0xfe,
};

struct input { const uint8_t *p, *end; };

struct scan {
	int nr_comps, width, height, restart;
	uint8_t sampling[4], quant[4], dc[4], ac[4];
	uint8_t *out, *out_end;
	int seen;
};

static size_t left(const struct input *in) { return in->end - in->p; }
static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

/* the unit has room for 162 symbols of every AC table; the DC tables share 12 places, 4 bits each */
static int read_huffman(struct jpeg_tables *t, struct input *in)
{
	static const struct { int first, room; } ac[2] = { { 0, 162 }, { 174, 162 } }, dc = { 162, 12 };
	int len;

	if (left(in) < 2)
		return -1;
	len = be16(in->p) - 2;
	in->p += 2;
	while (len > 0) {
		int is_ac, id, i, k, place, room, code = 0, n = 0;
		const uint8_t *count, *v;
		uint32_t *min_code, *offset;

		if (left(in) < 17)
			return -1;
		is_ac = in->p[0] >> 4;
		id = in->p[0] & 15;
		if (is_ac > 1 || id > 1)
			return -1;
		place = is_ac ? ac[id].first : dc.first;
		room = is_ac ? ac[id].room : dc.room;
		min_code = t->min_code[id * 2 + !is_ac];
		offset = t->offset[id * 2 + !is_ac];
		count = in->p + 1;
		v = in->p += 17;
		for (i = 0; i < 16; i++) {
			min_code[i] = code;
			offset[i] = (place + n - code) & 0x1ff;
			n += count[i];
			code = (code + count[i]) << 1;
		}
		if (n > room || left(in) < (size_t)n)
			return -1;
		for (k = 0; k < n; k++)
			if (is_ac)
				t->symbol[place + k] = v[k];
			else
				t->symbol[place + k] |= (v[k] & 15) << id * 4;
		in->p += n;
		len -= 17 + n;
	}
	return 0;
}

static int read_quant(struct jpeg_tables *t, struct input *in)
{
	int len, i;

	if (left(in) < 2)
		return -1;
	len = be16(in->p) - 2;
	in->p += 2;
	while (len > 0) {
		int wide, id;

		if (left(in) < 1)
			return -1;
		wide = in->p[0] >> 4 != 0;
		id = in->p[0] & 15;
		in->p++;
		if (id > 3 || left(in) < (size_t)64 << wide)
			return -1;
		for (i = 0; i < 64; i++, in->p += 1 + wide)
			t->quant[id][i] = wide ? be16(in->p) : in->p[0];
		len -= 1 + (64 << wide);
	}
	return 0;
}

static int read_frame(struct scan *s, struct input *in)
{
	int i, n;

	if (left(in) < 8)
		return -1;
	s->height = be16(in->p + 3);
	s->width = be16(in->p + 5);
	n = in->p[7];
	if (!s->width || !s->height || n < 1 || n > 4 || left(in) < (size_t)8 + 3 * n)
		return -1;
	s->nr_comps = n;
	for (i = 0; i < n; i++) {
		s->sampling[i] = in->p[9 + 3 * i];
		s->quant[i] = in->p[10 + 3 * i];
	}
	in->p += 8 + 3 * n;
	return 0;
}

/* The scan's header and data.  Stops at the marker behind the data, or at the end of the file. */
static int read_scan(struct scan *s, struct input *in)
{
	int i, n;
	uint8_t *o = s->out;

	if (left(in) < 3)
		return -1;
	n = in->p[2];
	if (n < 1 || n > 4 || left(in) < (size_t)6 + 2 * n)
		return -1;
	for (i = 0; i < n; i++) {
		s->dc[i] = in->p[4 + 2 * i] >> 4 & 3;
		s->ac[i] = in->p[4 + 2 * i] & 3;
	}
	in->p += 6 + 2 * n;
	s->seen = 1;
	while (left(in)) {
		if (s->out_end - o < 2)
			return -1;
		if (*in->p != 0xff) {
			*o++ = *in->p++;
			continue;
		}
		if (left(in) < 2)
			break;
		if (in->p[1] == 0xff) {		/* a fill byte */
			in->p++;
			continue;
		}
		if (in->p[1] && (in->p[1] < RST0 || in->p[1] > RST7))
			break;
		*o++ = *in->p++;
		*o++ = *in->p++;
	}
	s->out = o;
	return 0;
}

static int put_end(struct scan *s)
{
	if (s->out_end - s->out < 2)
		return -1;
	*s->out++ = 0xff;
	*s->out++ = EOI;
	return 0;
}

/* everything up to the end of the file; more than one picture is not looked for */
static int read_markers(struct jpeg_tables *t, struct scan *s, struct input *in)
{
	int ended = 0;

	while (left(in)) {
		int m, r = 0;

		if (*in->p++ != 0xff)
			continue;
		while (left(in) && *in->p == 0xff)
			in->p++;
		if (!left(in))
			break;
		m = *in->p++;
		switch (m) {
		case 0:
		case RST0 ... RST7:
		case SOI:
			break;
		case EOI:
			ended = 1;
			r = put_end(s);
			break;
		case DHT:
			r = read_huffman(t, in);
			break;
		case DQT:
			r = read_quant(t, in);
			break;
		case SOS:
			ended = 0;
			r = read_scan(s, in);
			break;
		case DRI:
			if (left(in) < 4)
				return -1;
			s->restart = be16(in->p + 2);
			in->p += 4;
			break;
		case APP0 ... COM: {
			size_t len;

			if (left(in) < 2)
				return -1;
			len = be16(in->p);
			if (len > left(in))
				return -1;
			in->p += len;
			break;
		}
		case JPG:
		case DAC:
			return -1;
		default:
			if (m < SOF0 || m > SOF15)
				return -1;
			r = read_frame(s, in);
		}
		if (r)
			return -1;
	}
	return ended ? 0 : put_end(s);
}

int jpegd_read_header(struct jpegd *d, const uint8_t *data, size_t len, uint8_t *out, size_t room)
{
	struct jpeg_tables *t = &d->tables;
	struct input in = { data, data + len };
	struct scan s = { .out = out, .out_end = out + room };
	int i;

	/* what a file leaves out keeps the values of the one before, except these */
	memset(t->symbol + 162, 0, 12 * sizeof t->symbol[0]);
	memset(t->quant, 0, sizeof t->quant);
	if (read_markers(t, &s, &in) || !s.nr_comps || !s.seen)
		return -1;
	t->head = ((s.nr_comps - 1) & 3) | (s.restart ? 4 : 0);
	t->nr_mbs = ((s.width + 15) >> 4) * ((s.height + 15) >> 4) - 1;
	t->restart = s.restart ? s.restart - 1 : 0;
	for (i = 0; i < 4; i++) {
		int blocks = (s.sampling[i] & 3) * (s.sampling[i] >> 4 & 3);

		t->comp[i] = ((blocks * 16 - 16) & 0xff) | s.quant[i] << 2 | (s.dc[i] & 1) << 1 | (s.ac[i] & 1);
	}
	d->width = s.width;
	d->height = s.height;
	return 0;
}
