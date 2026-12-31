/* SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "chip.h"
#include "hpf.h"

#define VERSION "Ingenic High Pass Filter 1.1.0"

static const int16_t coef_8khz[5] = { 3798, -7596, 3798, 7807, -3733 };
static const int16_t coef_default[5] = { 3665, -7330, 3665, 7285, -3280 };

int Hpf_Version(char *buf, char size)
{
	if (!buf || size < (int)sizeof VERSION) return -1;
	strcpy(buf, VERSION);
	return 0;
}

#if GEN2
/* The mix of float and double decides the last bit; keep it. */
void Hpf_gen_filter_coefficients(int16_t *coef, int rate, int cutoff)
{
	float w = tan((float)cutoff / (float)rate * 3.1415926);
	float n = (double)(w * w) + w * 1.4142 + 1.0;

	coef[0] = 1.0f / n * 4096.0f;
	coef[1] = coef[0] * -2;
	coef[2] = coef[0];
	coef[3] = -((w + w) * w - 2.0f) / n * 4096.0f;
	coef[4] = -(float)((double)(w * w) - w * 1.4142 + 1.0) / n * 4096.0f;
}
#endif

int hpf_setup(struct hpf *h, hpf_create_fn *create, int rate, int cutoff, int16_t own[5])
{
#if GEN2
	if (cutoff) {
		Hpf_gen_filter_coefficients(own, rate, cutoff);
		h->coef = own;
	} else
#endif
		h->coef = rate == 8000 ? coef_8khz : coef_default;
	create(h->x, h->y, 0, 0, 2, 4);
	return 0;
}

/*
 * The buffer is filtered in steps of 80 samples. When its length is not a
 * multiple of that, each step is a bit longer and overlaps the next one.
 */
int hpf_filter(struct hpf *h, hpf_process_fn *process, void *buf, int len, const char *who)
{
	int n = len / 160, i;

	/* fix: less than one step divided by zero */
	if (!n) n = 1;
	for (i = 0; i < n; i++) {
		if (process(h, (int16_t *)buf + 80 * i, len / 2 / n)) {
			printf("%s: Filter error\n", who);
			return -1;
		}
	}
	return 0;
}
