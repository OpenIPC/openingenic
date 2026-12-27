// SPDX-License-Identifier: MIT
/* Decode files, several at once, to raw frames, hashes or a JPEG */
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "stream.h"

#define MAX_FILES	16

struct task {
	struct stream stream;
	pthread_t thread;
	struct a1_scaler *scaler;
	unsigned int frames, damaged, errors;
	int ret;
};

static struct {
	const char *raw, *jpeg;
	bool hash, low_delay, any_core;
	uint32_t width, height;
	unsigned int max_frames;
	int quality;
	size_t max_memory;
} opt = { .quality = 85 };

static FILE *raw;

static uint64_t hash_bytes(uint64_t h, const uint8_t *p, size_t len)
{
	while (len--)
		h = (h ^ *p++) * 0x100000001b3ull;

	return h;
}

static int put_frame(struct task *t, struct a1_frame *f)
{
	uint64_t h = 0xcbf29ce484222325ull;
	uint8_t *plane[2];
	unsigned int i, y;
	int ret;

	ret = a1_frame_map(f, false, plane);
	if (ret)
		return ret;
	for (i = 0; i < 2; i++) {
		for (y = 0; y < f->height >> i; y++) {
			const uint8_t *line = plane[i] + (size_t)y * f->stride;

			if (opt.hash)
				h = hash_bytes(h, line, f->width);
			if (raw && fwrite(line, 1, f->width, raw) != f->width)
				ret = -EIO;
		}
	}
	a1_frame_unmap(f);
	if (opt.hash)
		printf("%s %u %" PRId64 " %ux%u %016" PRIx64 "%s\n",
		       t->stream.name, t->frames, f->pts, f->width, f->height,
		       h, f->flags & A1_FRAME_DAMAGED ? " damaged" : "");

	return ret;
}

static int put_jpeg(struct a1_frame *f)
{
	struct a1_jpeg *jpeg;
	const void *data;
	size_t size;
	FILE *out;
	int ret;

	ret = a1_jpeg_open(&jpeg);
	if (ret)
		return ret;
	ret = a1_jpeg_encode(jpeg, f, opt.quality, &data, &size);
	if (ret)
		goto out;
	out = fopen(opt.jpeg, "wb");
	if (!out || fwrite(data, 1, size, out) != size)
		ret = -EIO;
	if (out && fclose(out))
		ret = -EIO;
out:
	a1_jpeg_close(jpeg);
	return ret;
}

static int take_frames(struct task *t, struct a1_dec *dec)
{
	struct a1_frame *f, *scaled;
	int ret = 0;

	while ((f = a1_dec_get_frame(dec))) {
		if (opt.max_frames && t->frames >= opt.max_frames) {
			a1_frame_put(f);
			continue;
		}
		if (t->scaler) {
			ret = a1_scaler_run(t->scaler, f, &scaled);
			a1_frame_put(f);
			if (ret)
				return ret;
			f = scaled;
		}
		if (opt.hash || raw)
			ret = put_frame(t, f);
		t->damaged += !!(f->flags & A1_FRAME_DAMAGED);
		t->frames++;
		if (!ret && opt.jpeg && t->frames == opt.max_frames)
			ret = put_jpeg(f);
		a1_frame_put(f);
		if (ret)
			return ret;
	}

	return 0;
}

static void *run(void *arg)
{
	struct a1_dec_config config = { 0 };
	struct task *t = arg;
	struct a1_dec *dec;
	const uint8_t *au;
	ssize_t len;
	int64_t pts = 0;
	int ret;

	config.codec = t->stream.codec;
	config.flags = (opt.low_delay ? A1_DEC_LOW_DELAY : 0) |
		       (opt.any_core ? A1_DEC_ANY_CORE : 0);
	config.max_memory = opt.max_memory;
	t->ret = a1_dec_open(&dec, &config);
	if (t->ret)
		return NULL;
	if (opt.width)
		t->ret = a1_scaler_open(&t->scaler, A1_NV12, opt.width,
					opt.height, 1);
	while (!t->ret && (len = stream_next(&t->stream, &au))) {
		if (len < 0) {
			t->ret = len;
			break;
		}
		ret = a1_dec_decode(dec, au, len, pts);
		if (ret) {
			fprintf(stderr, "%s: access unit %" PRId64 ": %s\n",
				t->stream.name, pts, strerror(-ret));
			t->errors++;
		}
		pts++;
		t->ret = take_frames(t, dec);
		if (opt.max_frames && t->frames >= opt.max_frames)
			break;
	}
	a1_dec_flush(dec);
	if (!t->ret)
		t->ret = take_frames(t, dec);
	a1_scaler_close(t->scaler);
	a1_dec_close(dec);

	return NULL;
}

static int usage(void)
{
	fputs("usage: a1-decode [options] FILE.264|FILE.265...\n"
	      "  -o FILE   write the frames as raw NV12 (one input)\n"
	      "  -j FILE   write the last frame of -n (default 1) as a JPEG\n"
	      "  -q N      JPEG quality, 1 to 100\n"
	      "  -H        print a hash (FNV-1a, 64 bit) of each frame\n"
	      "  -n N      stop after N frames\n"
	      "  -s WxH    scale\n"
	      "  -M MB     memory limit for each stream\n"
	      "  -L        do not reorder\n"
	      "  -A        use a decoder core with an unknown ID\n", stderr);
	return 2;
}

int main(int argc, char **argv)
{
	static struct task tasks[MAX_FILES];
	unsigned int i, num;
	int c, ret = 0;

	while ((c = getopt(argc, argv, "o:j:q:Hn:s:M:LA")) != -1) {
		switch (c) {
		case 'o':
			opt.raw = optarg;
			break;
		case 'j':
			opt.jpeg = optarg;
			break;
		case 'q':
			opt.quality = atoi(optarg);
			break;
		case 'H':
			opt.hash = true;
			break;
		case 'n':
			opt.max_frames = strtoul(optarg, NULL, 0);
			break;
		case 's':
			if (sscanf(optarg, "%ux%u", &opt.width,
				   &opt.height) != 2)
				return usage();
			break;
		case 'M':
			opt.max_memory = strtoul(optarg, NULL, 0) << 20;
			break;
		case 'L':
			opt.low_delay = true;
			break;
		case 'A':
			opt.any_core = true;
			break;
		default:
			return usage();
		}
	}
	num = argc - optind;
	if (!num || num > MAX_FILES || (num > 1 && (opt.raw || opt.jpeg)))
		return usage();
	if (opt.jpeg && !opt.max_frames)
		opt.max_frames = 1;
	for (i = 0; i < num; i++) {
		ret = stream_open(&tasks[i].stream, argv[optind + i]);
		if (ret) {
			fprintf(stderr, "%s: %s\n", argv[optind + i],
				strerror(-ret));
			return 1;
		}
	}
	if (opt.raw) {
		raw = fopen(opt.raw, "wb");
		if (!raw) {
			perror(opt.raw);
			return 1;
		}
	}
	for (i = 0; i < num; i++) {
		if (pthread_create(&tasks[i].thread, NULL, run, &tasks[i])) {
			fputs("cannot start a thread\n", stderr);
			return 1;
		}
	}
	for (i = 0; i < num; i++) {
		struct task *t = &tasks[i];

		pthread_join(t->thread, NULL);
		if (t->ret)
			fprintf(stderr, "%s: %s\n", t->stream.name,
				strerror(-t->ret));
		printf("%s: %u frames, %u damaged, %u errors\n",
		       t->stream.name, t->frames, t->damaged, t->errors);
		ret |= t->ret || t->errors || !t->frames;
		stream_close(&t->stream);
	}
	if (raw && fclose(raw))
		ret = 1;

	return !!ret;
}
