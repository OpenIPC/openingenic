/* SPDX-License-Identifier: MIT */
/* One JPEG picture as a register list for the Helix unit of T10 to T30 and the JPEG core of T41. */
#include <stdbool.h>

#include "helix_list.h"
#include "helix_regs.h"
#include "jpeg_tab.h"

#if defined CHIP_T10 || defined CHIP_T20 || defined CHIP_T21 || defined CHIP_T30 || defined CHIP_T41
#define IS_T23 false
#else
#define IS_T23 true
#endif
#ifdef CHIP_T41
#define HAS_DIRECT true
#else
#define HAS_DIRECT IS_T23
#endif

/* The unit keeps length - 1 and the low 8 bits; longer codes begin with ones. */
#define HUFF_NONE 0xfff

static void fill(uint32_t *t, int n)
{
	while (n--)
		*t++ = HUFF_NONE;
}

/* 176 words: ten sizes for each run, end of block, run of 16, restart markers */
static void ac_codes(uint32_t *t, const struct jpeg_huffman *h)
{
	const uint8_t *sym = h->val;
	unsigned code = 0;
	int len, n;

	fill(t, 168);
	for (n = 0; n < 8; n++)
		t[168 + n] = 0xf00 | 0xd0 | n;

	for (len = 0; len < 16; len++, code <<= 1) {
		for (n = h->bits[len]; n--; code++) {
			int run = *sym >> 4, size = *sym & 15;
			int pos = size ? run * 10 + size - 1 : run ? 161 : 160;

			t[pos] = len << 8 | (code & 0xff);
			sym++;
		}
	}
}

/* 16 words */
static void dc_codes(uint32_t *t, const struct jpeg_huffman *h)
{
	const uint8_t *sym = h->val;
	unsigned code = 0;
	int len, n;

	fill(t, 16);
	for (len = 0; len < 16; len++, code <<= 1)
		for (n = h->bits[len]; n--; code++)
			t[*sym++] = len << 8 | (code & 0xff);
}

static void put_huffman(struct list *l)
{
	uint32_t t[384];
	int i;

	ac_codes(t, &jpeg_huff_ac[0]);
	ac_codes(t + 176, &jpeg_huff_ac[1]);
	dc_codes(t + 352, &jpeg_huff_dc[0]);
	dc_codes(t + 368, &jpeg_huff_dc[1]);
	for (i = 0; i < 384; i++)
		put(l, JPGC_HUFE + 4 * i, t[i]);
}

/* A picture in lines comes through the input block, which starts last. */
static void put_raw_input(struct list *l, const struct jpeg_picture *p)
{
	uint32_t v = 0x400b | p->format;

	put(l, EFE_GEOM, (p->mcu_h - 1) << 16 | bits(p->mcu_w - 1, 16, 0));
	put(l, EFE_RAWY_SBA, p->raw_y);
	put(l, EFE_RAWC_SBA, p->raw_c);
	put(l, EFE_RAWV_SBA, p->raw_v);
	put(l, EFE_RAW_STRD, p->stride_y << 16 | bits(p->stride_c, 16, 0));
	put(l, EFE_RAW_DBA, SRAM_RAW);
	if (IS_T23 && p->height & 15)
		v |= 1 << 7;
	/* read from the sensor's line buffer */
	if (HAS_DIRECT && p->raw_y >> 31 && p->width & 0x7f)
		v |= 1 << 29;
	put_last(l, EFE_CTRL, v);
}

unsigned jpeg_list(uint32_t *list, const struct jpeg_picture *p)
{
	struct list l = { list };
	int i;

	put(&l, HELIX_RC0000, 0);
	put(&l, JPGC_GLBI, 1);		/* lets the tables in */
	put_huffman(&l);
	for (i = 0; i < 256; i++)
		put(&l, JPGC_QMEM + 4 * i, p->quant[i]);

	put(&l, JPGC_STAT, 0);
	put(&l, JPGC_BSA, p->stream);
	if (p->format == JPEG_FMT_TILED) {
		put(&l, JPGC_P0A, p->tile_y);
		put(&l, JPGC_P1A, p->tile_c);
	} else {
		put(&l, JPGC_P0A, SRAM_RAW);
	}
	put(&l, JPGC_NMCU, p->last_mcu);
	put(&l, JPGC_NRSM, p->restart);
	put(&l, JPGC_P0C, 0x30);
	put(&l, JPGC_P1C, 7);
	put(&l, JPGC_P2C, 7);
	if (IS_T23)
		put(&l, JPGC_MAX_BS, 0x400000);

	if (p->format == JPEG_FMT_TILED) {
		put(&l, JPGC_GLBI, 0xa0021);
		put_last(&l, JPGC_TRIG, 7);
	} else {
		put(&l, JPGC_GLBI, 0xa0121);
		put(&l, JPGC_TRIG, 7);
		put_raw_input(&l, p);
	}
	return (l.p - list) / 2;
}
