/* SPDX-License-Identifier: MIT */
/*
 * ITU-T Recommendation G.726 (12/1990) with 14 bit linear PCM in place of the
 * A-law or mu-law side. Capital names in comments are the sub-blocks and
 * signals of section 4.2.
 */
#include <string.h>
#include "codec.h"

/* Tables 7 to 14, FUNCTW, FUNCTF. All by the magnitude IM of the code. */
static const struct mode {
	int rate, bits;
	int16_t limit[15];	/* lowest DLN of each magnitude but the first */
	int16_t dqln[16];
	int16_t wi[16];
	uint8_t fi[16];
} modes[] = {
	{ 16000, 2, { 261 }, { 116, 365 }, { -22, 439 }, { 0, 7 } },
	{ 24000, 3,
		{ 8, 218, 331 },
		{ -2048, 135, 273, 373 },
		{ -4, 30, 137, 582 },
		{ 0, 1, 2, 7 } },
	{ 32000, 4,
		{ -124, 80, 178, 246, 300, 349, 400 },
		{ -2048, 4, 135, 213, 273, 323, 373, 425 },
		{ -12, 18, 41, 64, 112, 198, 355, 1122 },
		{ 0, 0, 0, 1, 1, 1, 3, 7 } },
	{ 40000, 5,
		{ -122, -16, 68, 139, 198, 250, 298, 339,
		  378, 413, 445, 475, 502, 528, 553 },
		{ -2048, -66, 28, 104, 169, 224, 274, 318,
		  358, 395, 429, 459, 488, 514, 539, 566 },
		{ 14, 14, 24, 39, 40, 41, 58, 100,
		  141, 179, 219, 280, 358, 440, 529, 696 },
		{ 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 3, 4, 5, 6, 6 } },
};

static int magnitude(int x)
{
	return x < 0 ? -x : x;
}

static int limit(int x, int max)
{
	return x > max ? max : x < -max ? -max : x;
}

/* EXP of LOG, FLOATA, FLOATB, FMULT: the number of bits. */
static int exponent(unsigned x)
{
	return x ? 32 - __builtin_clz(x) : 0;
}

/* FLOATA, FLOATB */
static struct g726_float tofloat(int mag, int neg)
{
	int exp = exponent(mag);

	return (struct g726_float){ neg, exp, mag ? mag << 6 >> exp : 32 };
}

/* FMULT */
static int fmult(int coef, struct g726_float x)
{
	struct g726_float c = tofloat(magnitude(coef >> 2) & 8191, coef < 0);
	int exp = c.exp + x.exp;
	int mant = (c.mant * x.mant + 48) >> 4 << 7;
	int mag = exp <= 26 ? mant >> (26 - exp) : mant << (exp - 26) & 32767;

	return c.neg != x.neg ? -mag : mag;
}

/* ACCUM; the sums wrap at 16 bits */
static void estimate(const struct g726_state *s, int *se, int *sez)
{
	int i, sum = 0;

	for (i = 0; i < 6; i++) sum += fmult(s->b[i], s->dq[i]);
	*sez = (int16_t)sum >> 1;
	for (i = 0; i < 2; i++) sum += fmult(s->a[i], s->sr[i]);
	*se = (int16_t)sum >> 1;
}

/* LIMA, MIX */
static int scale_factor(const struct g726_state *s)
{
	int al = s->ap >= 256 ? 64 : s->ap >> 2;
	int slow = s->yl >> 6;

	/* the product is rounded to zero */
	return slow + (s->yu - slow) * al / 64;
}

/* LOG, SUBTB, QUAN */
static unsigned quantize(const struct mode *m, int d, int y)
{
	int all = (1 << m->bits) - 1, n = all >> 1;
	int mag = magnitude(d) & 32767, exp = exponent(mag >> 1);
	int dln = (exp << 7) + (mag << 7 >> exp & 127) - (y >> 2);
	int im;

	for (im = 0; im < n && dln >= m->limit[im]; im++);
	/* a code of zeros is not sent, but at 16 kbit/s */
	if (d < 0 || (!im && m->bits > 2)) return all - im;
	return im;
}

/* RECONST, ADDA, ANTILOG: the magnitude of DQ */
static int dequantize(int dqln, int y)
{
	int dql = dqln + (y >> 2);

	return dql < 0 ? 0 : (128 + (dql & 127)) << 7 >> (14 - (dql >> 7));
}

/* TRANS: a tone has ended with a jump of the difference signal. */
static int transition(const struct g726_state *s, int mag)
{
	int yint = s->yl >> 15, yfrac = s->yl >> 10 & 31;
	int thr = yint > 9 ? 31 << 10 : (32 + yfrac) << yint;

	return s->td && mag > (thr + (thr >> 1)) >> 1;
}

/* UPA1, UPA2, LIMC, LIMD; p is DQSEZ */
static void adapt_poles(struct g726_state *s, int p)
{
	int turn1 = (p < 0) != s->pk[0], turn2 = (p < 0) != s->pk[1];
	int a1 = s->a[0], a2 = s->a[1];
	int f = 4 * limit(a1, 8191);

	a1 -= a1 >> 8;
	a2 -= a2 >> 7;
	if (p) {
		a1 += turn1 ? -192 : 192;
		a2 += ((turn2 ? -16384 : 16384) + (turn1 ? f : -f)) >> 7;
	}
	s->a[1] = limit(a2, 12288);
	s->a[0] = limit(a1, 15360 - s->a[1]);
}

/* XOR, UPB */
static void adapt_zeros(struct g726_state *s, int mag, int neg)
{
	int leak = s->bits == 5 ? 9 : 8, i;

	for (i = 0; i < 6; i++) {
		s->b[i] -= s->b[i] >> leak;
		if (mag) s->b[i] += neg != s->dq[i].neg ? -128 : 128;
	}
}

/* FUNCTW, FILTD, LIMB, FILTE */
static void adapt_scale(struct g726_state *s, int wi, int y)
{
	int yu = y + ((32*wi - y) >> 5);

	s->yu = yu < 544 ? 544 : yu > 5120 ? 5120 : yu;
	s->yl += s->yu + (-s->yl >> 6);
}

/* FUNCTF, FILTA, FILTB, SUBTC, FILTC */
static void adapt_speed(struct g726_state *s, int fi, int y)
{
	int fast;

	s->dms += (512*fi - s->dms) >> 5;
	s->dml += (2048*fi - s->dml) >> 7;
	fast = y < 1536 || s->td || magnitude(4*s->dms - s->dml) >= s->dml >> 3;
	s->ap += (512*fast - s->ap) >> 4;
}

/* The part common to coder and decoder. Returns SR. */
static int step(struct g726_state *s, const struct mode *m, unsigned code, int y, int se, int sez)
{
	int neg = code >> (m->bits - 1);
	int im = neg ? (1 << m->bits) - 1 - code : code;
	int mag = dequantize(m->dqln[im], y);
	int dq = neg ? -mag : mag;
	int sr = (int16_t)(se + dq);
	int p = (int16_t)(dq + sez);	/* DQSEZ */
	int tr = transition(s, mag);

	adapt_scale(s, m->wi[im], y);
	adapt_poles(s, p);
	adapt_zeros(s, mag, neg);
	s->td = s->a[1] < -11776;	/* TONE */
	adapt_speed(s, m->fi[im], y);
	if (tr) {			/* TRIGA, TRIGB */
		memset(s->a, 0, sizeof s->a);
		memset(s->b, 0, sizeof s->b);
		s->td = 0;
		s->ap = 256;
	}

	memmove(s->dq + 1, s->dq, 5 * sizeof *s->dq);
	s->dq[0] = tofloat(mag, neg);
	s->sr[1] = s->sr[0];
	s->sr[0] = tofloat(magnitude(sr) & 32767, sr < 0);
	s->pk[1] = s->pk[0];
	s->pk[0] = p < 0;
	return sr;
}

static const struct mode *find_mode(int rate)
{
	int i;

	for (i = 0; i < 4; i++)
		if (modes[i].rate == rate) return modes + i;
	return 0;
}

struct g726_state *g726_init(struct g726_state *s, int rate)
{
	const struct mode *m = find_mode(rate);
	int i;

	if (!m) return 0;
	/* the reset values of table 6 */
	memset(s, 0, sizeof *s);
	s->rate = rate;
	s->bits = m->bits;
	s->yl = 34816;
	s->yu = 544;
	for (i = 0; i < 6; i++) s->dq[i] = tofloat(0, 0);
	for (i = 0; i < 2; i++) s->sr[i] = tofloat(0, 0);
	return s;
}

int g726_encode(struct g726_state *s, uint8_t *out, const int16_t *in, int samples)
{
	const struct mode *m = find_mode(s->rate);
	int i, n = 0, se, sez, y;
	unsigned code;

	for (i = 0; i < samples; i++) {
		estimate(s, &se, &sez);
		y = scale_factor(s);
		code = quantize(m, (int16_t)((in[i] >> 2) - se), y);
		step(s, m, code, y, se, sez);

		s->bitbuf = s->bitbuf << m->bits | code;
		s->bitcnt += m->bits;
		if (s->bitcnt < 8) continue;
		s->bitcnt -= 8;
		out[n++] = s->bitbuf >> s->bitcnt;
	}
	return n;
}

int g726_decode(struct g726_state *s, int16_t *out, const uint8_t *in, int bytes)
{
	const struct mode *m = find_mode(s->rate);
	int i = 0, n = 0, se, sez;
	unsigned code;

	for (;;) {
		if (s->bitcnt < m->bits) {
			if (i == bytes) return n;
			s->bitbuf = s->bitbuf << 8 | in[i++];
			s->bitcnt += 8;
		}
		s->bitcnt -= m->bits;
		code = s->bitbuf >> s->bitcnt & ((1 << m->bits) - 1);
		estimate(s, &se, &sez);
		out[n++] = 4 * step(s, m, code, scale_factor(s), se, sez);
	}
}
