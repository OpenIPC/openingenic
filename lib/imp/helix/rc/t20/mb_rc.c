/* SPDX-License-Identifier: MIT */
/*
 * T20: a QP for each macroblock.  Plain and dark macroblocks get a lower QP than the
 * picture, those with much detail a higher one.
 */
#include <stdlib.h>
#include <string.h>
#include "vpu_rc_t20.h"

/* Classes 1 to 3 are plain, 4 and 5 middle, 6 and 7 rich.  By class: one in the digit of its kind. */
enum { PLAIN = 1, MIDDLE = 0x10, RICH = 0x100 };
static const uint16_t kind[8] = { PLAIN, PLAIN, PLAIN, PLAIN, MIDDLE, MIDDLE, RICH, RICH };

/* The differences down and across in a macroblock, added up. */
struct sums { int down, across; };

#if defined(__mips__) && !defined(NO_MXU)
/*
 * A row of n macroblocks in MXU2, which GNU as does not know, hence the words.  T10 and
 * T20 have it.  The first four words are what the kernel wants to see before it switches
 * the unit on for a thread, and from then on it keeps the registers of that thread.
 */
static void row_sums(struct sums *sums, const uint8_t *luma, int stride, int n)
{
	register struct sums *a0 __asm__("$4") = sums, *a3 __asm__("$7") = sums + n;
	register const uint8_t *a1 __asm__("$5") = luma;
	register int a2 __asm__("$6") = stride;

	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x7000600c	# lib $vr0,12\n"
		".word 0x7000184c	# lib $vr1,3\n"
		".word 0x7000008c	# lib $vr2,0\n"
		".word 0x700048cc	# lib $vr3,9\n"
		".word 0x70000f4c	# lib $vr29,1\n"
		".word 0x70000f8d	# lih $vr30,1\n"
		".word 0x70000fce	# liw $vr31,1\n"
		"sll $2,$6,1\n"
		"addu $2,$2,$6\n"
		"addu $8,$5,$2\n"
		"addu $9,$8,$2\n"
		"sll $3,$6,3\n"
		"addu $10,$5,$3\n"
		"addu $11,$8,$3\n"
		"addu $12,$9,$3\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x71000054	# lu1q $vr1,0($8)\n"
		".word 0x71200094	# lu1q $vr2,0($9)\n"
		".word 0x70a008d4	# lu1q $vr3,1($5)\n"
		".word 0x71000914	# lu1q $vr4,1($8)\n"
		".word 0x71200954	# lu1q $vr5,1($9)\n"
		".word 0x4a2018cc	# subuab $vr3,$vr3,$vr0\n"
		".word 0x4a21210c	# subuab $vr4,$vr4,$vr1\n"
		".word 0x4a22294c	# subuab $vr5,$vr5,$vr2\n"
		".word 0x4a20080c	# subuab $vr0,$vr1,$vr0\n"
		".word 0x4a21104c	# subuab $vr1,$vr2,$vr1\n"
		".word 0x4a5d0029	# dotpuh $vr0,$vr0,$vr29\n"
		".word 0x4a5d0869	# dotpuh $vr1,$vr1,$vr29\n"
		".word 0x4a5d18e9	# dotpuh $vr3,$vr3,$vr29\n"
		".word 0x4a5d2129	# dotpuh $vr4,$vr4,$vr29\n"
		".word 0x4a5d2969	# dotpuh $vr5,$vr5,$vr29\n"
		".word 0x4a210019	# adduuh $vr0,$vr0,$vr1\n"
		".word 0x4a2418d9	# adduuh $vr3,$vr3,$vr4\n"
		".word 0x4a2518d9	# adduuh $vr3,$vr3,$vr5\n"
		".word 0x71400214	# lu1q $vr8,0($10)\n"
		".word 0x71600254	# lu1q $vr9,0($11)\n"
		".word 0x71800294	# lu1q $vr10,0($12)\n"
		".word 0x71400ad4	# lu1q $vr11,1($10)\n"
		".word 0x71600b14	# lu1q $vr12,1($11)\n"
		".word 0x71800b54	# lu1q $vr13,1($12)\n"
		".word 0x4a285acc	# subuab $vr11,$vr11,$vr8\n"
		".word 0x4a29630c	# subuab $vr12,$vr12,$vr9\n"
		".word 0x4a2a6b4c	# subuab $vr13,$vr13,$vr10\n"
		".word 0x4a284a0c	# subuab $vr8,$vr9,$vr8\n"
		".word 0x4a29524c	# subuab $vr9,$vr10,$vr9\n"
		".word 0x4a5d4229	# dotpuh $vr8,$vr8,$vr29\n"
		".word 0x4a5d4a69	# dotpuh $vr9,$vr9,$vr29\n"
		".word 0x4a5d5ae9	# dotpuh $vr11,$vr11,$vr29\n"
		".word 0x4a5d6329	# dotpuh $vr12,$vr12,$vr29\n"
		".word 0x4a5d6b69	# dotpuh $vr13,$vr13,$vr29\n"
		".word 0x4a294219	# adduuh $vr8,$vr8,$vr9\n"
		".word 0x4a2c5ad9	# adduuh $vr11,$vr11,$vr12\n"
		".word 0x4a2d5ad9	# adduuh $vr11,$vr11,$vr13\n"
		".word 0x4a280019	# adduuh $vr0,$vr0,$vr8\n"
		".word 0x4a2b18d9	# adduuh $vr3,$vr3,$vr11\n"
		"addiu $5,$5,16\n"
		"addiu $8,$8,16\n"
		"addiu $9,$9,16\n"
		".word 0x4a5e002a	# dotpuw $vr0,$vr0,$vr30\n"
		".word 0x4a5e18ea	# dotpuw $vr3,$vr3,$vr30\n"
		"addiu $10,$10,16\n"
		"addiu $11,$11,16\n"
		"addiu $12,$12,16\n"
		".word 0x4a5f002b	# dotpud $vr0,$vr0,$vr31\n"
		".word 0x4a5f18eb	# dotpud $vr3,$vr3,$vr31\n"
		"addiu $4,$4,8\n"
		".word 0x72001034	# mtcpuuw $2,$vr0[0]\n"
		".word 0x72021834	# mtcpuuw $3,$vr0[2]\n"
		".word 0x720068f4	# mtcpuuw $13,$vr3[0]\n"
		".word 0x720270f4	# mtcpuuw $14,$vr3[2]\n"
		"addu $2,$2,$3\n"
		"addu $13,$13,$14\n"
		"sw $2,-8($4)\n"
		"bne $4,$7,1b\n"
		"sw $13,-4($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2), "r"(a3)
		: "$2", "$3", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "memory");
}
#else
/* Three lines from each half, with one column of the right neighbour. */
static void row_sums(struct sums *sums, const uint8_t *luma, int stride, int n)
{
	for (; n--; sums++, luma += 16) {
		const uint8_t *p = luma;

		*sums = (struct sums){ 0, 0 };
		for (int half = 0; half < 2; half++, p += 8 * stride)
			for (int y = 0; y <= 6; y += 3)
				for (int x = 0; x < 16; x++) {
					const uint8_t *q = p + y * stride + x;

					sums->across += abs(q[1] - q[0]);
					if (y < 6)
						sums->down += abs(q[3 * stride] - q[0]);
				}
	}
}
#endif

static int texture_class(int down, int across)
{
	static const uint16_t down_max[6] = { 200, 350, 500, 1500, 2500, 4500 };
	static const uint16_t across_max[6] = { 180, 310, 450, 1200, 2200, 4200 };
	int class;

	for (class = 1; class < 7; class++)
		if (down < down_max[class - 1] && across < across_max[class - 1])
			break;
	return class;
}

/*
 * A macroblock follows its neighbours if six of the eight are of one other kind.  The
 * kinds are counted by columns of three, which are used three times.
 */
static void smooth_classes(uint8_t *classes, int w, int h)
{
	for (int y = 1; y < h - 1; y++) {
		uint8_t *c = classes + y * w + 1, *end = c + w - 2;
		int left = kind[c[-1 - w]] + kind[c[-1]] + kind[c[-1 + w]];
		int above_below = kind[c[-w]] + kind[c[w]];

		for (; c < end; c++) {
			int next = kind[c[1 - w]] + kind[c[1 + w]], right = next + kind[c[1]];
			int own = kind[*c], most = (left + above_below + right + 0x222) & 0x888;

			if (most && most != own << 3) {
				*c = most == PLAIN << 3 ? 3 : most == RICH << 3 ? 6 : own == PLAIN ? 4 : 5;
				own = most >> 3;
			}
			left = above_below + own;
			above_below = next;
		}
	}
}

void rc20_mb_classes(struct rc20 *rc, const uint8_t *luma, int stride)
{
	uint8_t *class = rc->mb_class, *dark = rc->mb_luma;
	struct sums sums[64];

	for (int y = 0; y < rc->mb_h; y++, luma += 16 * stride)
		for (int x = 0, n; x < rc->mb_w; x += n) {
			n = rc->mb_w - x < 64 ? rc->mb_w - x : 64;
			row_sums(sums, luma + 16 * x, stride, n);
			for (int i = 0; i < n; i++) {
				*class++ = texture_class(sums[i].down, sums[i].across);
				*dark++ = luma[8 * stride + 16 * (x + i) + 7];
			}
		}
	smooth_classes(rc->mb_class, rc->mb_w, rc->mb_h);
}

/* Offsets by class: none for a picture nearly all plain or with hardly anything plain. */
static void choose_offsets(struct rc20 *rc)
{
	static const int8_t offsets[7] = { -1, -1, -1, -1, 0, 3, 7 };
	int mbs = rc->mb_w * rc->mb_h, plains = 0, riches = 0, low;
	float plain, rich;

	for (int i = 0; i < mbs; i++) {
		plains += rc->mb_class[i] < 4;
		riches += rc->mb_class[i] > 5;
	}
	plain = (float)plains * 100.0f / (float)mbs;
	rich = (float)riches * 100.0f / (float)mbs;

	memset(rc->class_offset, 0, sizeof rc->class_offset);
	if (plain < 12 || plain > 91 || rc->qp < 25)
		return;
	memcpy(rc->class_offset, offsets, sizeof offsets);
	low = rc->qp < 36;
	if (plain > 81)
		low = rc->qp < 33 && rich > 16;
	else if (plain > 51)
		low = low && rich > 40;
	else if (plain > 21)
		low = low && rich > 70;
	else
		low = low && rich > 80;
	if (low)
		rc->class_offset[6] = 6;
}

/*
 * The form the encoder reads: a QP with bit 7 set, or how many more times it comes,
 * less one; the first byte is the highest of a word.
 */
static int pack(uint32_t *map, const uint8_t *qp, int n)
{
	int bytes = 0, run = 0;

#define PUT(v) (map[bytes / 4] |= (uint32_t)(uint8_t)(v) << (24 - bytes % 4 * 8), bytes++)
	memset(map, 0, RC20_MAP_WORDS(n) * sizeof *map);
	for (int i = 0; i < n; i++) {
		if (i && qp[i] == qp[i - 1]) {
			run++;
			if (i == n - 1)
				PUT(run - 1);
			if (run == 128) {	/* at the very end the original puts it twice, too */
				PUT(run - 1);
				run = 0;
			}
			continue;
		}
		if (run)
			PUT(run - 1);
		PUT(qp[i] | 0x80);
		run = 0;
	}
#undef PUT
	return (bytes + 3) / 4;
}

static uint8_t to_qp(uint8_t v)
{
	return v > 51 ? 51 : v ? v : 1;
}

static int log2_floor(unsigned v)
{
	return 31 - __builtin_clz(v);
}

static void make_map(struct rc20 *rc, int again)
{
	int mbs = rc->mb_w * rc->mb_h, base = rc->qp;
	uint8_t *qp = rc->mb_qp;
	int sum = 0;

	for (int i = 0; i < mbs; i++) {
		int class = rc->mb_class[i], v;

		if (class < 4 && again && base > 40) {
			qp[i] = 35;
		} else {
			/* from the first plain macroblock on 40 is the limit for all, as in the original */
			if (class < 4 && !again && base > 40)
				base = 40;
			v = base + rc->class_offset[class - 1];
			if (class < 4 && !again && rc->mb_luma[i] < 128)
				v += log2_floor(rc->mb_luma[i] + 1) - 8;
			qp[i] = to_qp(v);	/* below 0 gives 51, as in the original */
		}
		sum += qp[i];
	}
	rc->map_words = pack(rc->map, qp, mbs);
	rc->map_mean = (float)sum / (float)mbs;
}

void rc20_mb_map(struct rc20 *rc)
{
	choose_offsets(rc);
	make_map(rc, 0);
}

/* The picture is encoded again with another QP. */
void rc20_mb_map_again(struct rc20 *rc)
{
	make_map(rc, 1);
}
