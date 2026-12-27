// SPDX-License-Identifier: MIT
/*
 * fuzz [-n rounds] [-s seed] [-f failures per 1000] [-d dump] FILE...
 *
 * Decodes damaged copies of the files' access units and holds on to random
 * frames meanwhile. On the build host it runs against mock.c with the
 * sanitizers on, on the A1 against the kernel. A round with an undamaged
 * stream has to give all its frames, in order; on the build host -d writes the
 * registers and tables of those rounds to a file, for regs.py.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "a1media.h"

#define MAX_FILES	64
#define ROUND_AUS	12
#define HELD		4

extern int mock_fail __attribute__((weak));
extern FILE *mock_dump __attribute__((weak));

struct input {
	const char *name;
	enum a1_codec codec;
	uint8_t *data;
	size_t size;
	size_t *au;
	unsigned int num;
};

struct stats {
	unsigned long frames, damaged, errors;
};

static int load(struct input *in, const char *name)
{
	FILE *f = fopen(name, "rb");
	size_t pos = 0, len, max = 0;

	if (!f)
		return -1;
	fseek(f, 0, SEEK_END);
	in->size = ftell(f);
	rewind(f);
	in->name = name;
	in->codec = strstr(name, "264") ? A1_H264 : A1_H265;
	in->data = malloc(in->size);
	if (!in->data || fread(in->data, 1, in->size, f) != in->size)
		return -1;
	fclose(f);
	while (pos < in->size) {
		if (in->num + 2 > max) {
			max = max * 2 + 64;
			in->au = realloc(in->au, max * sizeof(*in->au));
		}
		len = a1_au_length(in->codec, in->data + pos, in->size - pos,
				   true);
		in->au[in->num++] = pos;
		pos += len;
		in->au[in->num] = pos;
	}

	return in->num ? 0 : -1;
}

static size_t mutate(uint8_t *p, size_t len, size_t max, const struct input *in)
{
	unsigned int n = 1 + rand() % 8, k;
	size_t a, b, span;

	while (n-- && len > 8) {
		/* most of what can go wrong is near the front */
		span = rand() % 3 ? (len < 96 ? len : 96) : len;
		a = rand() % span;
		switch (rand() % 8) {
		case 0:
		case 1:
			p[a] ^= 1 << rand() % 8;
			break;
		case 2:
			p[a] = rand();
			break;
		case 3:
			for (k = 0; k < 16 && a + k < len; k++)
				p[a + k] = rand();
			break;
		case 4:
			len = a + 1;
			break;
		case 5:
			b = rand() % (len - a);
			memmove(p + a, p + a + b, len - a - b);
			len -= b;
			break;
		case 6:
			b = rand() % 256;
			if (len + b > max)
				break;
			memmove(p + a + b, p + a, len - a);
			memcpy(p + a, in->data + rand() % (in->size - b), b);
			len += b;
			break;
		case 7:
			p[a] = rand() & 1 ? 0xff : 0;
			break;
		}
	}

	return len;
}

static void take(struct a1_dec *dec, struct a1_frame *held[HELD],
		 struct stats *st, int hold)
{
	struct a1_frame *f;
	uint8_t *plane[2];
	unsigned int i;

	while ((f = a1_dec_get_frame(dec))) {
		st->frames++;
		st->damaged += !!(f->flags & A1_FRAME_DAMAGED);
		if (!(rand() % 8) && !a1_frame_map(f, false, plane)) {
			volatile uint8_t sum = plane[0][0];

			sum += plane[0][(f->height - 1) * f->stride + f->width - 1];
			sum += plane[1][(f->height / 2 - 1) * f->stride +
					f->width - 1];
			(void)sum;
			a1_frame_unmap(f);
		}
		i = rand() % HELD;
		a1_frame_put(held[i]);
		held[i] = f;
		if (!hold || rand() % 2) {
			a1_frame_put(f);
			held[i] = NULL;
		}
	}
}

static int feed(struct a1_dec *dec, const uint8_t *data, size_t len, int64_t pts,
		struct a1_frame *held[HELD], struct stats *st, int hold)
{
	unsigned int i;
	int ret;

	ret = a1_dec_decode(dec, data, len, pts);
	if (ret == -EAGAIN) {
		take(dec, held, st, 0);
		for (i = 0; i < HELD; i++) {
			a1_frame_put(held[i]);
			held[i] = NULL;
		}
		ret = a1_dec_decode(dec, data, len, pts);
		if (ret == -EAGAIN) {
			puts("FUZZ: no room with all frames returned");
			exit(1);
		}
	}
	take(dec, held, st, hold);
	st->errors += ret != 0;

	return ret;
}

static struct a1_dec *open_decoder(enum a1_codec codec, unsigned int flags)
{
	struct a1_dec_config config = {
		.codec = codec, .flags = flags,
		.frames = HELD, .max_memory = 48 << 20,
	};
	struct a1_dec *dec;
	int ret = a1_dec_open(&dec, &config);

	if (ret) {
		printf("FUZZ: open: %s\n", strerror(-ret));
		exit(1);
	}

	return dec;
}

static void clean_round(const struct input *in)
{
	struct a1_dec *dec = open_decoder(in->codec, 0);
	struct a1_frame *held[HELD] = { NULL };
	struct stats st = { 0 };
	unsigned int i;

	for (i = 0; i < in->num; i++)
		if (feed(dec, in->data + in->au[i], in->au[i + 1] - in->au[i],
			 i, held, &st, 0))
			printf("FUZZ: %s: access unit %u refused\n", in->name, i);
	a1_dec_flush(dec);
	take(dec, held, &st, 0);
	a1_dec_close(dec);
	printf("FUZZ: %s: %u access units, %lu frames, %lu damaged\n", in->name,
	       in->num, st.frames, st.damaged);
	if (st.errors || st.damaged || st.frames != in->num)
		exit(1);
}

int main(int argc, char **argv)
{
	static struct input in[MAX_FILES];
	struct a1_dec *dec[2] = { NULL };
	struct a1_frame *held[2][HELD] = { { NULL } };
	struct stats st = { 0 };
	unsigned long rounds = 1000, r;
	unsigned int num = 0, seed = 1, i, first, k;
	uint8_t *buf = NULL;
	size_t size = 0;
	int opt, fail = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((opt = getopt(argc, argv, "n:s:f:d:")) != -1) {
		if (opt == 'n')
			rounds = strtoul(optarg, NULL, 0);
		else if (opt == 's')
			seed = strtoul(optarg, NULL, 0);
		else if (opt == 'f')
			fail = atoi(optarg);
		else if (opt == 'd' && &mock_dump)
			mock_dump = fopen(optarg, "w");
		else
			return 2;
	}
	for (; optind < argc && num < MAX_FILES; optind++) {
		if (load(&in[num], argv[optind])) {
			printf("FUZZ: cannot read %s\n", argv[optind]);
			return 2;
		}
		clean_round(&in[num]);
		if (in[num].size > size)
			size = in[num].size;
		num++;
	}
	if (!num)
		return 2;
	if (&mock_dump && mock_dump) {
		fclose(mock_dump);
		mock_dump = NULL;
	}
	size += 4096;
	buf = malloc(size);
	srand(seed);
	if (&mock_fail)
		mock_fail = fail;

	for (r = 0; r < rounds; r++) {
		const struct input *f = &in[rand() % num];

		k = f->codec;
		if (dec[k] && !(rand() % 50)) {
			a1_dec_close(dec[k]);
			dec[k] = NULL;
		}
		if (!dec[k])
			dec[k] = open_decoder(f->codec, rand() % 4 ? 0 :
						       A1_DEC_LOW_DELAY);
		first = rand() % 2 ? 0 : rand() % f->num;
		for (i = first; i < f->num && i < first + ROUND_AUS; i++) {
			size_t len = f->au[i + 1] - f->au[i];

			if (!(rand() % 16))
				continue;
			memcpy(buf, f->data + f->au[i], len);
			if (rand() % 3 == 0)
				len = mutate(buf, len, size, f);
			feed(dec[k], buf, len, i, held[k], &st, 1);
		}
		if (!(rand() % 4))
			a1_dec_flush(dec[k]);
		if (r % 1000 == 999)
			printf("FUZZ: %lu rounds\n", r + 1);
	}
	for (k = 0; k < 2; k++) {
		if (dec[k])
			a1_dec_close(dec[k]);
		for (i = 0; i < HELD; i++)
			a1_frame_put(held[k][i]);
	}
	for (i = 0; i < num; i++) {
		free(in[i].data);
		free(in[i].au);
	}
	free(buf);
	printf("FUZZ: done, seed %u: %lu rounds, %lu frames, %lu damaged, "
	       "%lu errors\n", seed, rounds, st.frames, st.damaged, st.errors);

	return 0;
}
