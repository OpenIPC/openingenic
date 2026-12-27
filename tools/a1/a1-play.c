// SPDX-License-Identifier: MIT
/* Play files to the display, one on the whole screen or several in a grid */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "stream.h"

#define MAX_FILES	16

struct tile {
	struct stream stream;
	struct a1_dec *dec;
	struct a1_scaler *scaler;
	/* size the scaler makes */
	uint32_t width, height;
	int64_t pts;
	bool fed, ended;
	unsigned int frames, damaged, errors;
};

static struct tile tiles[MAX_FILES];
static struct a1_display *display;
static volatile sig_atomic_t stop;
static bool loop;

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

/* the next frame, NULL at the end of the file */
static struct a1_frame *tile_next(struct tile *t)
{
	struct a1_frame *f;
	const uint8_t *au;
	ssize_t len;

	while (!(f = a1_dec_get_frame(t->dec))) {
		if (t->ended || stop)
			return NULL;
		len = stream_next(&t->stream, &au);
		if (len > 0) {
			t->errors += a1_dec_decode(t->dec, au, len,
						   t->pts++) != 0;
			t->fed = true;
			continue;
		}
		a1_dec_flush(t->dec);
		if (len || !loop || !t->fed || stream_rewind(&t->stream))
			t->ended = true;
		t->fed = false;
	}
	t->frames++;
	t->damaged += !!(f->flags & A1_FRAME_DAMAGED);

	return f;
}

/* a cell's picture keeps its proportions; one that fits is not touched */
static int tile_fit(struct tile *t, struct a1_frame **frame, uint32_t cell_w,
		    uint32_t cell_h)
{
	struct a1_frame *f = *frame, *scaled;
	uint32_t w = cell_w, h = cell_h;
	int ret;

	if ((uint64_t)f->width * cell_h > (uint64_t)f->height * cell_w)
		h = (uint64_t)cell_w * f->height / f->width;
	else
		w = (uint64_t)cell_h * f->width / f->height;
	w &= ~1;
	h &= ~1;
	if (w < 16 || h < 16)
		return -EINVAL;
	if (w == f->width && h == f->height && !(f->x & 7) && !(f->y & 1))
		return 0;
	if (!t->scaler || t->width != w || t->height != h) {
		a1_scaler_close(t->scaler);
		t->scaler = NULL;
		/* on the screen, waiting for it, and being written */
		ret = a1_scaler_open(&t->scaler, A1_NV12, w, h, 3);
		if (ret)
			return ret;
		t->width = w;
		t->height = h;
	}
	ret = a1_scaler_run(t->scaler, f, &scaled);
	if (ret)
		return ret;
	a1_frame_put(f);
	*frame = scaled;

	return 0;
}

static void wait_until(struct timespec *t, unsigned int fps)
{
	struct timespec now;

	t->tv_nsec += 1000000000 / fps;
	if (t->tv_nsec >= 1000000000) {
		t->tv_nsec -= 1000000000;
		t->tv_sec++;
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	/* late: do not try to catch up */
	if (now.tv_sec > t->tv_sec ||
	    (now.tv_sec == t->tv_sec && now.tv_nsec > t->tv_nsec)) {
		*t = now;
		return;
	}
	clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, t, NULL);
}

static int play(unsigned int num, unsigned int fps, unsigned long max)
{
	uint32_t width, height, cell_w, cell_h;
	unsigned int grid = 1, i, shown;
	struct timespec due;
	unsigned long n;
	int ret = 0;

	while (grid * grid < num)
		grid++;
	a1_display_size(display, &width, &height);
	cell_w = width / grid & ~1;
	cell_h = height / grid & ~1;
	clock_gettime(CLOCK_MONOTONIC, &due);
	for (n = 0; !stop && (!max || n < max); n++) {
		shown = 0;
		for (i = 0; i < num && !ret; i++) {
			struct a1_frame *f = tile_next(&tiles[i]);

			if (!f)
				continue;
			ret = tile_fit(&tiles[i], &f, cell_w, cell_h);
			if (!ret)
				ret = a1_display_set(display, i, f,
					i % grid * cell_w +
					((cell_w - f->width) / 2 & ~1),
					i / grid * cell_h +
					((cell_h - f->height) / 2 & ~1));
			a1_frame_put(f);
			shown++;
		}
		if (ret || !shown)
			break;
		if (fps)
			wait_until(&due, fps);
		ret = a1_display_commit(display);
		if (ret)
			break;
	}

	return ret;
}

static int usage(void)
{
	fputs("usage: a1-play [options] FILE.264|FILE.265...\n"
	      "  -o hdmi|vga  output, default the first that is connected\n"
	      "  -m WxH       display mode, default the monitor's\n"
	      "  -r FPS       frames per second, 0 as fast as it goes\n"
	      "  -n N         stop after N frames\n"
	      "  -w SECONDS   leave the last frame on\n"
	      "  -l           loop\n"
	      "  -A           use a decoder core with an unknown ID\n", stderr);
	return 2;
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_handler = on_signal };
	struct a1_dec_config config = { .frames = 3 };
	enum a1_output output = A1_OUTPUT_ANY;
	uint32_t width = 0, height = 0;
	unsigned int num, i, fps = 25, hold = 0;
	unsigned long max = 0;
	int c, ret;

	while ((c = getopt(argc, argv, "o:m:r:n:w:lA")) != -1) {
		switch (c) {
		case 'o':
			if (!strcmp(optarg, "hdmi"))
				output = A1_OUTPUT_HDMI;
			else if (!strcmp(optarg, "vga"))
				output = A1_OUTPUT_VGA;
			else
				return usage();
			break;
		case 'm':
			if (sscanf(optarg, "%ux%u", &width, &height) != 2)
				return usage();
			break;
		case 'r':
			fps = strtoul(optarg, NULL, 0);
			break;
		case 'n':
			max = strtoul(optarg, NULL, 0);
			break;
		case 'w':
			hold = strtoul(optarg, NULL, 0);
			break;
		case 'l':
			loop = true;
			break;
		case 'A':
			config.flags |= A1_DEC_ANY_CORE;
			break;
		default:
			return usage();
		}
	}
	num = argc - optind;
	if (!num || num > MAX_FILES)
		return usage();
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	for (i = 0; i < num; i++) {
		ret = stream_open(&tiles[i].stream, argv[optind + i]);
		config.codec = tiles[i].stream.codec;
		if (!ret)
			ret = a1_dec_open(&tiles[i].dec, &config);
		if (ret) {
			fprintf(stderr, "%s: %s\n", argv[optind + i],
				strerror(-ret));
			return 1;
		}
	}
	ret = a1_display_open(&display, output, width, height);
	if (ret) {
		fprintf(stderr, "display: %s\n", strerror(-ret));
		return 1;
	}
	ret = play(num, fps, max);
	if (ret)
		fprintf(stderr, "playing: %s\n", strerror(-ret));
	else if (hold && !stop)
		sleep(hold);
	for (i = 0; i < num; i++) {
		struct tile *t = &tiles[i];

		printf("%s: %u frames, %u damaged, %u errors\n",
		       t->stream.name, t->frames, t->damaged, t->errors);
		a1_scaler_close(t->scaler);
		a1_dec_close(t->dec);
		stream_close(&t->stream);
	}
	a1_display_close(display);

	return !!ret;
}
