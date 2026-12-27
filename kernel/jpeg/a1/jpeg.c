// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Ingenic A1 JPEG encoder and decoder (HELIX)
 *
 * Copyright (c) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#include "../../vdec/a1/codec.h"

#define CGU_SRBC0			0xf0
#define SRBC0_JPEG_RESET		BIT(22)
#define SRBC0_JPEG_STOP			BIT(21)
#define SRBC0_JPEG_STOPPED		BIT(20)

#define SCH_CTRL			0x00000
#define SCH_CTRL_IRQ_RES		BIT(29)
#define SCH_CTRL_IRQ_CHAIN		BIT(20)
#define SCH_CTRL_IRQ_STREAM		BIT(17)
#define SCH_CTRL_IRQ_END		BIT(16)
#define SCH_CTRL_IRQ_MASK		GENMASK(20, 16)
#define SCH_CTRL_FAST_AXI		BIT(9)
#define SCH_STATUS			0x00034
#define SCH_STATUS_JPEG_END		BIT(4)
#define SCH_STATUS_END			BIT(0)
#define SCH_CHAIN			0x00084
#define SCH_CHAIN_RUN			BIT(0)

#define EFE_CTRL			0x40000
#define EFE_CTRL_JPEG			(1 << 14)
#define EFE_CTRL_NV12			(2 << 2)
#define EFE_CTRL_ENABLE			BIT(1)
#define EFE_CTRL_RUN			BIT(0)
#define EFE_SIZE			0x40004
#define EFE_SRC_Y			0x40010
#define EFE_SRC_C			0x40014
#define EFE_WORK			0x40030
#define EFE_SRC_V			0x40034
#define EFE_STRIDE			0x40038

#define TCSM_FLUSH			0xc0000

#define JPGC_TRIG			0xe0000
#define JPGC_TRIG_RUN			0x7
#define JPGC_CTRL			0xe0004
#define JPGC_CTRL_OPEN			0x1
#define JPGC_CTRL_ENCODE		0xa0121
#define JPGC_CTRL_DECODE		0xa0029
#define JPGC_STATUS			0xe0008
#define JPGC_STATUS_END			BIT(31)
#define JPGC_STATUS_BYTES		GENMASK(23, 0)
#define JPGC_STREAM			0xe000c
#define JPGC_WORK			0xe0010
#define JPGC_DST_Y			0xe0010
#define JPGC_DST_C			0xe0014
#define JPGC_MCUS			0xe0028
#define JPGC_RESTART			0xe002c
#define JPGC_COMP(n)			(0xe0030 + (n) * 4)
#define JPGC_COMP_LUMA			0x30
#define JPGC_COMP_CHROMA		0x07
#define JPGC_COMP_NONE			0xf0
#define JPGC_FORMAT			0xe0040
#define JPGC_FORMAT_NV12		BIT(15)
#define JPGC_BURST			0xe0068
#define JPGC_BURST_ENCODE		0x400000
#define JPGC_HUFF_BASE			0xe1200
#define JPGC_HUFF_MIN			0xe1300
#define JPGC_QUANT			0xe1400
#define JPGC_HUFF			0xe1800

/* the engine's own memory, as it addresses it itself */
#define JPEG_SRAM			0xf0000

#define CHAIN_VALID			BIT(31)
#define CHAIN_LAST			BIT(30)
#define CHAIN_SIZE			SZ_8K

#define HUFF_AC(chroma)			((chroma) * 176)
#define HUFF_DC(chroma)			(352 + (chroma) * 16)
#define HUFF_EOB			160
#define HUFF_ZRL			161
#define HUFF_RESTART			168
#define HUFF_WORDS			384

#define DEC_TABLES			4
#define DEC_TABLE(ac, id)		((id) << 1 | !(ac))
#define DEC_SYMBOLS			336
#define DEC_AC_SYMBOLS			162
#define DEC_DC_SYMBOLS			12
#define DEC_DC				162
#define DEC_AC(id)			((id) * 174)
/* what the engine may read of the zeros after a scan, per macroblock */
#define DEC_MAX_PAD			512
#define DEC_STREAM_END			64

#define JPEG_MIN			16
#define JPEG_MAX			4096
#define JPEG_STRIDE_ALIGN		16
#define JPEG_HEADER_SIZE		623
#define JPEG_QUALITY			80
#define JPEG_MIN_QUANT			2
/* no macroblock gets larger with quantisers of JPEG_MIN_QUANT and up */
#define JPEG_MB_BYTES			768
#define JPEG_TIMEOUT			msecs_to_jiffies(500)

static bool decode;
module_param(decode, bool, 0444);
MODULE_PARM_DESC(decode, "Register the JPEG decoder, untested on hardware (default: off)");

enum { JPEG_SRC, JPEG_DST };
enum { JPEG_ENCODER, JPEG_DECODER };

static const u8 jpeg_zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

static const u8 jpeg_quant[2][64] = {
	{
		16, 11, 10, 16, 24, 40, 51, 61,
		12, 12, 14, 19, 26, 58, 60, 55,
		14, 13, 16, 24, 40, 57, 69, 56,
		14, 17, 22, 29, 51, 87, 80, 62,
		18, 22, 37, 56, 68, 109, 103, 77,
		24, 35, 55, 64, 81, 104, 113, 92,
		49, 64, 78, 87, 103, 121, 120, 101,
		72, 92, 95, 98, 112, 100, 103, 99,
	}, {
		17, 18, 24, 47, 99, 99, 99, 99,
		18, 21, 26, 66, 99, 99, 99, 99,
		24, 26, 56, 99, 99, 99, 99, 99,
		47, 66, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99,
	},
};

/* ITU-T T.81 Annex K: DC and AC, luma and chroma */
static const u8 jpeg_dht[] = {
	0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01,
	0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
	0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00,
	0xb5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05,
	0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11,
	0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
	0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52,
	0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
	0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
	0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53,
	0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67,
	0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
	0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
	0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9,
	0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
	0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
	0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8,
	0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
	0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01,
	0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
	0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00,
	0xb5, 0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05,
	0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04,
	0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
	0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33,
	0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
	0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
	0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a,
	0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66,
	0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
	0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94,
	0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
	0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
	0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4,
	0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
	0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

struct jpeg_header {
	u32 width;
	u32 height;
	u32 min[DEC_TABLES][16];
	u32 base[DEC_TABLES][16];
	u32 symbols[DEC_SYMBOLS];
	/* the all-zero code of each table: its length and its symbol */
	u8 zero[DEC_TABLES][2];
	u8 quant[4][64];
	u8 quants;
	u8 id[3];
	u8 comp[3];
	size_t size;
};

struct jpeg {
	struct device *dev;
	void __iomem *base;
	u32 sram;
	struct regmap *cgu;
	struct clk_bulk_data *clks;
	int num_clks;
	struct v4l2_device v4l2_dev;
	struct video_device vdev[2];
	struct v4l2_m2m_dev *m2m_dev;
	struct mutex lock;
	struct delayed_work timeout;
	bool busy;
	spinlock_t busy_lock;
	u32 status;
	void (*release)(void);
	__le32 *chain;
	dma_addr_t chain_dma;
	u32 huff[HUFF_WORDS];
	struct jpeg_header header;
};

struct jpeg_ctx {
	struct v4l2_fh fh;
	struct jpeg *jpeg;
	bool decode;
	struct v4l2_pix_format pix[2];
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *quality;
	u8 quant[2][64];
	void *stream;
	dma_addr_t stream_dma;
	size_t stream_size;
	size_t stream_used;
	u32 sequence;
};

static struct jpeg_ctx *to_ctx(struct file *file)
{
	return container_of(file_to_v4l2_fh(file), struct jpeg_ctx, fh);
}

static struct v4l2_pix_format *jpeg_pix(struct jpeg_ctx *ctx, u32 type)
{
	return &ctx->pix[V4L2_TYPE_IS_OUTPUT(type) ? JPEG_SRC : JPEG_DST];
}

/* A code is its length less one and its low eight bits */
static void jpeg_init_huffman(struct jpeg *jpeg)
{
	const u8 *dht = jpeg_dht;
	unsigned int i, len, n;

	for (i = 0; i < HUFF_WORDS; i++)
		jpeg->huff[i] = 0xfff;
	for (i = 0; i < 8; i++) {
		jpeg->huff[HUFF_AC(0) + HUFF_RESTART + i] = 0xfd0 + i;
		jpeg->huff[HUFF_AC(1) + HUFF_RESTART + i] = 0xfd0 + i;
	}

	while (dht < jpeg_dht + sizeof(jpeg_dht)) {
		const u8 *count = dht + 5, *symbol = dht + 21;
		bool ac = dht[4] >> 4, chroma = dht[4] & 1;
		u32 code = 0;

		for (len = 0; len < 16; len++, code <<= 1) {
			for (n = 0; n < count[len]; n++, code++, symbol++) {
				if (!ac)
					i = HUFF_DC(chroma) + *symbol;
				else if (*symbol == 0x00)
					i = HUFF_AC(chroma) + HUFF_EOB;
				else if (*symbol == 0xf0)
					i = HUFF_AC(chroma) + HUFF_ZRL;
				else
					i = HUFF_AC(chroma) +
					    (*symbol >> 4) * 10 +
					    (*symbol & 0xf) - 1;
				jpeg->huff[i] = len << 8 | (code & 0xff);
			}
		}
		dht += 2 + get_unaligned_be16(dht + 2);
	}
}

static void jpeg_set_quality(struct jpeg_ctx *ctx, u32 quality)
{
	u32 scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	unsigned int i, t;

	for (t = 0; t < 2; t++)
		for (i = 0; i < 64; i++)
			ctx->quant[t][i] =
				clamp((jpeg_quant[t][jpeg_zigzag[i]] * scale +
				       50) / 100, JPEG_MIN_QUANT, 255);
}

/* 2^(11 + shift) / q in 11 bits, the shift above it */
static u32 jpeg_reciprocal(u32 q)
{
	u32 shift = ilog2(q);

	if (is_power_of_2(q))
		shift--;

	return shift << 11 | DIV_ROUND_CLOSEST(2048 << shift, q);
}

static size_t jpeg_write_header(struct jpeg_ctx *ctx, u8 *buf)
{
	static const u8 app0[] = {
		0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0,
		0, 1, 0, 1, 0, 0,
	};
	static const u8 comps[] = { 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1 };
	static const u8 sos[] = {
		0xff, 0xda, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0,
	};
	u8 *p = buf;
	unsigned int t;

	BUILD_BUG_ON(sizeof(app0) + 2 * 69 + 9 + sizeof(comps) +
		     sizeof(jpeg_dht) + sizeof(sos) != JPEG_HEADER_SIZE);

	memcpy(p, app0, sizeof(app0));
	p += sizeof(app0);
	for (t = 0; t < 2; t++) {
		*p++ = 0xff;
		*p++ = 0xdb;
		*p++ = 0;
		*p++ = 67;
		*p++ = t;
		memcpy(p, ctx->quant[t], 64);
		p += 64;
	}
	*p++ = 0xff;
	*p++ = 0xc0;
	*p++ = 0;
	*p++ = 17;
	*p++ = 8;
	put_unaligned_be16(ctx->pix[JPEG_SRC].height, p);
	put_unaligned_be16(ctx->pix[JPEG_SRC].width, p + 2);
	p += 4;
	memcpy(p, comps, sizeof(comps));
	p += sizeof(comps);
	memcpy(p, jpeg_dht, sizeof(jpeg_dht));
	p += sizeof(jpeg_dht);
	memcpy(p, sos, sizeof(sos));
	p += sizeof(sos);

	return p - buf;
}

static bool jpeg_parse_dht(struct jpeg_header *hdr, const u8 *p, size_t len)
{
	while (len) {
		unsigned int i, n, id, table, index, total = 0;
		u32 code = 0;
		bool ac;

		if (len < 17 || p[0] & ~0x11)
			return false;
		ac = p[0] >> 4;
		id = p[0] & 1;
		for (i = 1; i <= 16; i++)
			total += p[i];
		if (!total || total > (ac ? DEC_AC_SYMBOLS : DEC_DC_SYMBOLS) ||
		    len < 17 + total)
			return false;

		table = DEC_TABLE(ac, id);
		index = ac ? DEC_AC(id) : DEC_DC;
		if (!ac)
			for (i = 0; i < DEC_DC_SYMBOLS; i++)
				hdr->symbols[DEC_DC + i] &= id ? 0x0f : 0xf0;
		for (i = 0; i < 16; i++, code <<= 1) {
			hdr->min[table][i] = code;
			hdr->base[table][i] = (index - code) & 0x1ff;
			for (n = 0; n < p[1 + i]; n++, code++, index++) {
				u8 symbol = p[17 + index -
					      (ac ? DEC_AC(id) : DEC_DC)];

				if (!code) {
					hdr->zero[table][0] = i + 1;
					hdr->zero[table][1] = symbol;
				}
				if (ac)
					hdr->symbols[index] = symbol;
				else if (symbol < DEC_DC_SYMBOLS)
					hdr->symbols[index] |= symbol << id * 4;
				else
					return false;
			}
			if (code > 2 << i)
				return false;
		}
		p += 17 + total;
		len -= 17 + total;
	}

	return true;
}

static bool jpeg_parse_dqt(struct jpeg_header *hdr, const u8 *p, size_t len)
{
	for (; len; p += 65, len -= 65) {
		if (len < 65 || p[0] > 3)
			return false;
		memcpy(hdr->quant[p[0]], p + 1, 64);
		hdr->quants |= BIT(p[0]);
	}

	return true;
}

/* 8 bits a sample, 4:2:0 */
static bool jpeg_parse_sof(struct jpeg_header *hdr, const u8 *p, size_t len)
{
	unsigned int i;

	if (len != 15 || p[0] != 8 || p[5] != 3)
		return false;
	hdr->height = get_unaligned_be16(p + 1);
	hdr->width = get_unaligned_be16(p + 3);
	for (i = 0; i < 3; i++) {
		const u8 *c = p + 6 + i * 3;

		if (c[1] != (i ? 0x11 : 0x22) || c[2] > 3)
			return false;
		hdr->id[i] = c[0];
		hdr->comp[i] = (i ? 0 : 3) << 4 | c[2] << 2;
	}

	return true;
}

static bool jpeg_parse_sos(struct jpeg_header *hdr, const u8 *p, size_t len)
{
	unsigned int i;

	if (!hdr->width || len != 10 || p[0] != 3 || p[7] || p[8] != 63 || p[9])
		return false;
	for (i = 0; i < 3; i++) {
		const u8 *c = p + 1 + i * 2;

		if (c[0] != hdr->id[i] || c[1] & ~0x11 ||
		    !(hdr->quants & BIT(hdr->comp[i] >> 2 & 3)))
			return false;
		hdr->comp[i] |= c[1] >> 4 << 1 | (c[1] & 1);
	}

	return true;
}

static bool jpeg_parse_header(struct jpeg_header *hdr, const u8 *buf,
			      size_t size)
{
	size_t pos = 2, len;
	const u8 *p;
	bool ok;

	memset(hdr, 0, sizeof(*hdr));
	/* a picture of a video may leave the usual tables out */
	for (p = jpeg_dht; p < jpeg_dht + sizeof(jpeg_dht); p += len + 2) {
		len = get_unaligned_be16(p + 2);
		jpeg_parse_dht(hdr, p + 4, len - 2);
	}

	if (size < 4 || buf[0] != 0xff || buf[1] != 0xd8)
		return false;
	while (pos + 4 <= size) {
		u8 marker = buf[pos + 1];

		if (buf[pos] != 0xff)
			return false;
		if (marker == 0xff) {
			pos++;
			continue;
		}
		len = get_unaligned_be16(buf + pos + 2);
		p = buf + pos + 4;
		if (len < 2 || len > size - pos - 2)
			return false;
		pos += len + 2;
		len -= 2;

		switch (marker) {
		case 0xc0:
			ok = jpeg_parse_sof(hdr, p, len);
			break;
		case 0xc4:
			ok = jpeg_parse_dht(hdr, p, len);
			break;
		case 0xda:
			hdr->size = pos;
			return jpeg_parse_sos(hdr, p, len);
		case 0xdb:
			ok = jpeg_parse_dqt(hdr, p, len);
			break;
		case 0xdd:
			ok = len == 2 && !get_unaligned_be16(p);
			break;
		case 0xe0 ... 0xef:
		case 0xfe:
			ok = true;
			break;
		default:
			ok = false;
		}
		if (!ok)
			return false;
	}

	return false;
}

static void jpeg_reset(struct jpeg *jpeg)
{
	u32 val;

	regmap_set_bits(jpeg->cgu, CGU_SRBC0, SRBC0_JPEG_STOP);
	if (regmap_read_poll_timeout_atomic(jpeg->cgu, CGU_SRBC0, val,
					    val & SRBC0_JPEG_STOPPED, 1, 10000))
		dev_err(jpeg->dev, "the bus did not stop\n");
	regmap_set_bits(jpeg->cgu, CGU_SRBC0, SRBC0_JPEG_RESET);
	regmap_clear_bits(jpeg->cgu, CGU_SRBC0,
			  SRBC0_JPEG_RESET | SRBC0_JPEG_STOP);
}

static __le32 *jpeg_chain(__le32 *p, u32 reg, u32 val)
{
	*p++ = cpu_to_le32(val);
	*p++ = cpu_to_le32(CHAIN_VALID | reg);

	return p;
}

/* without the driver of the video decoder there is nothing to wait for */
static bool jpeg_claim(struct jpeg *jpeg)
{
	int (*claim)(void) = symbol_get(a1_codec_claim);
	int ret;

	if (!claim)
		return true;
	ret = claim();
	if (!ret)
		jpeg->release = symbol_get(a1_codec_release);
	symbol_put(a1_codec_claim);
	if (ret)
		dev_err(jpeg->dev, "the video decoder does not finish\n");

	return !ret;
}

static void jpeg_unclaim(struct jpeg *jpeg)
{
	if (!jpeg->release)
		return;
	jpeg->release();
	jpeg->release = NULL;
	symbol_put(a1_codec_release);
}

static bool jpeg_start(struct jpeg *jpeg)
{
	unsigned long flags;

	if (!jpeg_claim(jpeg))
		return false;
	jpeg_reset(jpeg);
	spin_lock_irqsave(&jpeg->busy_lock, flags);
	jpeg->busy = true;
	writel(SCH_CTRL_FAST_AXI | SCH_CTRL_IRQ_RES | SCH_CTRL_IRQ_CHAIN |
	       SCH_CTRL_IRQ_STREAM | SCH_CTRL_IRQ_END, jpeg->base + SCH_CTRL);
	writel(jpeg->chain_dma | SCH_CHAIN_RUN, jpeg->base + SCH_CHAIN);
	spin_unlock_irqrestore(&jpeg->busy_lock, flags);

	schedule_delayed_work(&jpeg->timeout, JPEG_TIMEOUT);

	return true;
}

static bool jpeg_encode(struct jpeg_ctx *ctx)
{
	struct jpeg *jpeg = ctx->jpeg;
	struct v4l2_pix_format *pix = &ctx->pix[JPEG_SRC];
	u32 mbw = DIV_ROUND_UP(pix->width, 16);
	u32 mbh = DIV_ROUND_UP(pix->height, 16);
	__le32 *p = jpeg->chain;
	unsigned int i;
	dma_addr_t src;

	jpeg_set_quality(ctx, v4l2_ctrl_g_ctrl(ctx->quality));
	src = vb2_dma_contig_plane_dma_addr(
			&v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx)->vb2_buf, 0);

	p = jpeg_chain(p, TCSM_FLUSH, 0);
	p = jpeg_chain(p, JPGC_CTRL, JPGC_CTRL_OPEN);
	for (i = 0; i < HUFF_WORDS; i++)
		p = jpeg_chain(p, JPGC_HUFF + i * 4, jpeg->huff[i]);
	for (i = 0; i < 128; i++)
		p = jpeg_chain(p, JPGC_QUANT + i * 4,
			       jpeg_reciprocal(ctx->quant[i / 64][i % 64]));
	p = jpeg_chain(p, JPGC_STATUS, 0);
	p = jpeg_chain(p, JPGC_STREAM, ctx->stream_dma);
	p = jpeg_chain(p, JPGC_WORK, jpeg->sram);
	p = jpeg_chain(p, JPGC_MCUS, mbw * mbh - 1);
	p = jpeg_chain(p, JPGC_RESTART, 0);
	p = jpeg_chain(p, JPGC_COMP(0), JPGC_COMP_LUMA);
	p = jpeg_chain(p, JPGC_COMP(1), JPGC_COMP_CHROMA);
	p = jpeg_chain(p, JPGC_COMP(2), JPGC_COMP_CHROMA);
	p = jpeg_chain(p, JPGC_COMP(3), JPGC_COMP_CHROMA);
	p = jpeg_chain(p, JPGC_BURST, JPGC_BURST_ENCODE);
	p = jpeg_chain(p, JPGC_CTRL, JPGC_CTRL_ENCODE);
	p = jpeg_chain(p, JPGC_TRIG, JPGC_TRIG_RUN);
	p = jpeg_chain(p, EFE_SIZE, (mbh - 1) << 16 | (mbw - 1));
	p = jpeg_chain(p, EFE_SRC_Y, src);
	p = jpeg_chain(p, EFE_SRC_C, src + pix->bytesperline * pix->height);
	p = jpeg_chain(p, EFE_SRC_V, 0);
	p = jpeg_chain(p, EFE_STRIDE,
		       pix->bytesperline << 16 | pix->bytesperline);
	p = jpeg_chain(p, EFE_WORK, jpeg->sram);
	jpeg_chain(p, CHAIN_LAST | EFE_CTRL, EFE_CTRL_JPEG | EFE_CTRL_NV12 |
		   EFE_CTRL_ENABLE | EFE_CTRL_RUN);

	dma_sync_single_for_device(jpeg->dev, ctx->stream_dma,
				   ctx->stream_size, DMA_FROM_DEVICE);

	return jpeg_start(jpeg);
}

static enum dma_data_direction jpeg_stream_dir(struct jpeg_ctx *ctx)
{
	return ctx->decode ? DMA_TO_DEVICE : DMA_FROM_DEVICE;
}

/* The bits a block takes when the stream has only zeros left */
static u32 jpeg_zero_block_bits(const struct jpeg_header *hdr, u8 comp)
{
	const u8 *dc = hdr->zero[DEC_TABLE(false, comp & 1)];
	const u8 *ac = hdr->zero[DEC_TABLE(true, comp >> 1 & 1)];
	u32 bits = dc[0] + dc[1];

	/* the end of the block, or a run and a value for each step */
	if (!ac[1])
		return bits + ac[0];

	return bits + DIV_ROUND_UP(63, (ac[1] >> 4) + 1) *
		      (ac[0] + (ac[1] & 0xf));
}

static size_t jpeg_zero_pad(const struct jpeg_header *hdr, u32 mbs)
{
	u32 bits = 0;
	unsigned int i;

	for (i = 0; i < 3; i++)
		bits += ((hdr->comp[i] >> 4) + 1) *
			jpeg_zero_block_bits(hdr, hdr->comp[i]);
	if (bits > DEC_MAX_PAD * 8)
		return 0;

	return DIV_ROUND_UP(bits, 8) * (mbs + 1) + DEC_STREAM_END;
}

/* The length of the scan if nothing but an EOI ends it */
static size_t jpeg_scan_size(const u8 *buf, size_t size)
{
	const u8 *p = buf, *end = buf + size;

	while ((p = memchr(p, 0xff, end - p)) && p + 1 < end) {
		if (p[1] == 0xd9)
			return p - buf;
		if (p[1])
			break;
		p += 2;
	}

	return 0;
}

static void jpeg_free_stream(struct jpeg_ctx *ctx)
{
	if (ctx->stream)
		dma_free_noncoherent(ctx->jpeg->dev, ctx->stream_size,
				     ctx->stream, ctx->stream_dma,
				     jpeg_stream_dir(ctx));
	ctx->stream = NULL;
	ctx->stream_size = 0;
	ctx->stream_used = 0;
}

static bool jpeg_alloc_stream(struct jpeg_ctx *ctx, size_t size)
{
	jpeg_free_stream(ctx);
	ctx->stream = dma_alloc_noncoherent(ctx->jpeg->dev, size,
					    &ctx->stream_dma,
					    jpeg_stream_dir(ctx), GFP_KERNEL);
	if (!ctx->stream)
		return false;
	ctx->stream_size = size;
	/* its zeros are still in the cache */
	ctx->stream_used = size;

	return true;
}

/* The scan from its own start, its EOI, and zeros for all it may lack */
static bool jpeg_copy_scan(struct jpeg_ctx *ctx, const u8 *buf, size_t size)
{
	struct jpeg_header *hdr = &ctx->jpeg->header;
	struct v4l2_pix_format *dst = &ctx->pix[JPEG_DST];
	size_t pad, used;
	u8 *stream;

	if (!jpeg_parse_header(hdr, buf, size) ||
	    hdr->width != ctx->pix[JPEG_SRC].width ||
	    hdr->height != ctx->pix[JPEG_SRC].height)
		return false;

	buf += hdr->size;
	size = jpeg_scan_size(buf, size - hdr->size);
	pad = jpeg_zero_pad(hdr, dst->width * dst->height / 256);
	if (!size || !pad || (size + pad > ctx->stream_size &&
			      !jpeg_alloc_stream(ctx, size + pad)))
		return false;

	stream = ctx->stream;
	used = max(size + 2, ctx->stream_used);
	dma_sync_single_for_cpu(ctx->jpeg->dev, ctx->stream_dma, used,
				DMA_TO_DEVICE);
	memcpy(stream, buf, size + 2);
	memset(stream + size + 2, 0, used - size - 2);
	ctx->stream_used = size + 2;
	dma_sync_single_for_device(ctx->jpeg->dev, ctx->stream_dma, used,
				   DMA_TO_DEVICE);

	return true;
}

static bool jpeg_load_stream(struct jpeg_ctx *ctx, struct vb2_buffer *vb)
{
	size_t size = vb2_get_plane_payload(vb, 0);
	const u8 *buf = vb2_plane_vaddr(vb, 0);
	bool ok;
	u8 *copy;

	if (!buf || size > ctx->pix[JPEG_SRC].sizeimage)
		return false;

	/* user space can still write to its buffer */
	copy = kvmalloc(size, GFP_KERNEL);
	if (!copy)
		return false;
	memcpy(copy, buf, size);
	ok = jpeg_copy_scan(ctx, copy, size);
	kvfree(copy);

	return ok;
}

/* The low bits of each length's first code, eight at most */
static __le32 *jpeg_chain_min(__le32 *p, unsigned int table, const u32 *min)
{
	u32 reg = JPGC_HUFF_MIN + table * 16;
	u32 mid = 0, high = 0;
	u64 low = 0;
	unsigned int i;

	for (i = 0; i < 8; i++)
		low = low << (i + 1) | (min[i] & GENMASK(i, 0));
	for (i = 0; i < 4; i++) {
		mid = mid << 8 | (min[8 + i] & 0xff);
		high = high << 8 | (min[12 + i] & 0xff);
	}
	p = jpeg_chain(p, reg, high);
	p = jpeg_chain(p, reg + 4, mid);
	p = jpeg_chain(p, reg + 8, lower_32_bits(low));

	return jpeg_chain(p, reg + 12, upper_32_bits(low));
}

static bool jpeg_decode(struct jpeg_ctx *ctx)
{
	struct jpeg *jpeg = ctx->jpeg;
	struct jpeg_header *hdr = &jpeg->header;
	struct v4l2_pix_format *pix = &ctx->pix[JPEG_DST];
	__le32 *p = jpeg->chain;
	unsigned int i;
	dma_addr_t dst;

	if (!jpeg_load_stream(ctx,
			      &v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx)->vb2_buf))
		return false;
	dst = vb2_dma_contig_plane_dma_addr(
			&v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx)->vb2_buf, 0);

	p = jpeg_chain(p, TCSM_FLUSH, 0);
	p = jpeg_chain(p, JPGC_CTRL, JPGC_CTRL_OPEN);
	for (i = 0; i < DEC_TABLES; i++)
		p = jpeg_chain_min(p, i, hdr->min[i]);
	for (i = 0; i < DEC_TABLES * 16; i++)
		p = jpeg_chain(p, JPGC_HUFF_BASE + i * 4,
			       hdr->base[i / 16][i % 16]);
	for (i = 0; i < DEC_SYMBOLS; i++)
		p = jpeg_chain(p, JPGC_HUFF + i * 4, hdr->symbols[i]);
	for (i = 0; i < 256; i++)
		p = jpeg_chain(p, JPGC_QUANT + i * 4,
			       hdr->quant[i / 64][i % 64]);
	p = jpeg_chain(p, JPGC_STATUS, 0);
	p = jpeg_chain(p, JPGC_STREAM, ctx->stream_dma);
	p = jpeg_chain(p, JPGC_DST_Y, dst);
	p = jpeg_chain(p, JPGC_DST_C, dst + pix->width * pix->height);
	p = jpeg_chain(p, JPGC_MCUS, pix->width * pix->height / 256 - 1);
	p = jpeg_chain(p, JPGC_RESTART, 0);
	p = jpeg_chain(p, JPGC_FORMAT, JPGC_FORMAT_NV12 | (pix->width / 16 - 1));
	for (i = 0; i < 3; i++)
		p = jpeg_chain(p, JPGC_COMP(i), hdr->comp[i]);
	p = jpeg_chain(p, JPGC_COMP(3), JPGC_COMP_NONE);
	p = jpeg_chain(p, JPGC_CTRL, JPGC_CTRL_DECODE);
	jpeg_chain(p, CHAIN_LAST | JPGC_TRIG, JPGC_TRIG_RUN);

	return jpeg_start(jpeg);
}

static bool jpeg_write_picture(struct jpeg_ctx *ctx, struct vb2_buffer *vb,
			       size_t len)
{
	u8 *buf = vb2_plane_vaddr(vb, 0);
	size_t size;

	if (!buf || !len || len > ctx->stream_size ||
	    JPEG_HEADER_SIZE + len + 2 > vb2_plane_size(vb, 0))
		return false;

	dma_sync_single_for_cpu(ctx->jpeg->dev, ctx->stream_dma, len,
				DMA_FROM_DEVICE);
	size = jpeg_write_header(ctx, buf);
	memcpy(buf + size, ctx->stream, len);
	size += len;
	buf[size++] = 0xff;
	buf[size++] = 0xd9;
	vb2_set_plane_payload(vb, 0, size);

	return true;
}

static void jpeg_finish(struct jpeg *jpeg, bool ok, size_t len)
{
	struct jpeg_ctx *ctx = v4l2_m2m_get_curr_priv(jpeg->m2m_dev);
	enum vb2_buffer_state state = VB2_BUF_STATE_DONE;
	struct vb2_v4l2_buffer *src, *dst;

	jpeg_unclaim(jpeg);
	if (!ctx)
		return;

	src = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
	if (ok && ctx->decode) {
		vb2_set_plane_payload(&dst->vb2_buf, 0,
				      ctx->pix[JPEG_DST].sizeimage);
	} else if (!ok || !jpeg_write_picture(ctx, &dst->vb2_buf, len)) {
		vb2_set_plane_payload(&dst->vb2_buf, 0, 0);
		state = VB2_BUF_STATE_ERROR;
	}
	v4l2_m2m_buf_copy_metadata(src, dst);
	dst->flags |= V4L2_BUF_FLAG_KEYFRAME;
	src->sequence = ctx->sequence;
	dst->sequence = ctx->sequence++;
	v4l2_m2m_buf_done(src, state);
	v4l2_m2m_buf_done(dst, state);
	v4l2_m2m_job_finish(jpeg->m2m_dev, ctx->fh.m2m_ctx);
}

/* Whoever takes the engine ends its job */
static bool jpeg_take(struct jpeg *jpeg)
{
	unsigned long flags;
	bool busy;

	spin_lock_irqsave(&jpeg->busy_lock, flags);
	busy = jpeg->busy;
	jpeg->busy = false;
	spin_unlock_irqrestore(&jpeg->busy_lock, flags);

	return busy;
}

static irqreturn_t jpeg_irq(int irq, void *data)
{
	struct jpeg *jpeg = data;
	u32 status = readl(jpeg->base + SCH_STATUS);

	if (!status)
		return IRQ_NONE;
	writel(readl(jpeg->base + SCH_CTRL) &
	       ~(SCH_CTRL_IRQ_RES | SCH_CTRL_IRQ_MASK), jpeg->base + SCH_CTRL);
	if (!jpeg_take(jpeg))
		return IRQ_HANDLED;
	jpeg->status = status;

	return IRQ_WAKE_THREAD;
}

static irqreturn_t jpeg_irq_thread(int irq, void *data)
{
	struct jpeg *jpeg = data;
	u32 done = SCH_STATUS_END | SCH_STATUS_JPEG_END;
	u32 val = readl(jpeg->base + JPGC_STATUS);
	bool ok = true;

	cancel_delayed_work_sync(&jpeg->timeout);
	writel(val & ~JPGC_STATUS_END, jpeg->base + JPGC_STATUS);
	if ((jpeg->status & done) != done) {
		dev_err(jpeg->dev, "failed, status %#x\n", jpeg->status);
		ok = false;
	}
	jpeg_finish(jpeg, ok, val & JPGC_STATUS_BYTES);

	return IRQ_HANDLED;
}

static void jpeg_timeout(struct work_struct *work)
{
	struct jpeg *jpeg = container_of(to_delayed_work(work), struct jpeg,
					 timeout);

	if (!jpeg_take(jpeg))
		return;

	dev_err(jpeg->dev, "did not finish, status %#x\n",
		readl(jpeg->base + SCH_STATUS));
	jpeg_reset(jpeg);
	jpeg_finish(jpeg, false, 0);
}

static void jpeg_device_run(void *priv)
{
	struct jpeg_ctx *ctx = priv;

	if (!(ctx->decode ? jpeg_decode(ctx) : jpeg_encode(ctx)))
		jpeg_finish(ctx->jpeg, false, 0);
}

static const struct v4l2_m2m_ops jpeg_m2m_ops = {
	.device_run = jpeg_device_run,
};

/* The engine reads whole macroblocks, so past the last line of chroma */
static u32 jpeg_source_size(const struct v4l2_pix_format *pix)
{
	return pix->bytesperline * (pix->height + ALIGN(pix->height, 16) / 2);
}

static int jpeg_querycap(struct file *file, void *priv,
			 struct v4l2_capability *cap)
{
	strscpy(cap->driver, "jpeg-a1", sizeof(cap->driver));
	strscpy(cap->card, video_devdata(file)->name, sizeof(cap->card));

	return 0;
}

static int jpeg_enum_fmt(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	if (f->index)
		return -EINVAL;
	f->pixelformat = jpeg_pix(to_ctx(file), f->type)->pixelformat;

	return 0;
}

static int jpeg_enum_framesizes(struct file *file, void *priv,
				struct v4l2_frmsizeenum *fsize)
{
	u32 step = 2;

	if (to_ctx(file)->decode)
		step = fsize->pixel_format == V4L2_PIX_FMT_JPEG ? 1 : 16;
	if (fsize->index || (fsize->pixel_format != V4L2_PIX_FMT_NV12 &&
			     fsize->pixel_format != V4L2_PIX_FMT_JPEG))
		return -EINVAL;
	fsize->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fsize->stepwise.min_width = JPEG_MIN;
	fsize->stepwise.max_width = JPEG_MAX;
	fsize->stepwise.step_width = step;
	fsize->stepwise.min_height = JPEG_MIN;
	fsize->stepwise.max_height = JPEG_MAX;
	fsize->stepwise.step_height = step;

	return 0;
}

static int jpeg_g_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	f->fmt.pix = *jpeg_pix(to_ctx(file), f->type);

	return 0;
}

static void jpeg_fill_src(struct v4l2_pix_format *pix)
{
	v4l_bound_align_image(&pix->width, JPEG_MIN, JPEG_MAX, 1,
			      &pix->height, JPEG_MIN, JPEG_MAX, 1, 0);
	pix->bytesperline = ALIGN(clamp(pix->bytesperline, pix->width,
					JPEG_MAX), JPEG_STRIDE_ALIGN);
	pix->sizeimage = jpeg_source_size(pix);
	pix->pixelformat = V4L2_PIX_FMT_NV12;
	pix->field = V4L2_FIELD_NONE;
}

static void jpeg_fill_dst(struct v4l2_pix_format *pix,
			  const struct v4l2_pix_format *src)
{
	u32 max = src->width * src->height * 3 + SZ_4K;

	pix->width = src->width;
	pix->height = src->height;
	pix->sizeimage = pix->sizeimage ?
			 clamp(pix->sizeimage, SZ_4K, max) :
			 src->width * src->height + SZ_4K;
	pix->bytesperline = 0;
	pix->pixelformat = V4L2_PIX_FMT_JPEG;
	pix->field = V4L2_FIELD_NONE;
	pix->colorspace = src->colorspace;
	pix->xfer_func = src->xfer_func;
	pix->ycbcr_enc = src->ycbcr_enc;
	pix->quantization = src->quantization;
}

static void jpeg_fill_stream(struct v4l2_pix_format *pix)
{
	u32 max;

	pix->width = clamp(pix->width, JPEG_MIN, JPEG_MAX);
	pix->height = clamp(pix->height, JPEG_MIN, JPEG_MAX);
	max = pix->width * pix->height * 3 + SZ_4K;
	pix->sizeimage = pix->sizeimage ?
			 clamp(pix->sizeimage, SZ_4K, max) :
			 pix->width * pix->height + SZ_4K;
	pix->bytesperline = 0;
	pix->pixelformat = V4L2_PIX_FMT_JPEG;
	pix->field = V4L2_FIELD_NONE;
}

/* The engine writes whole macroblocks and has no stride */
static void jpeg_fill_picture(struct v4l2_pix_format *pix,
			      const struct v4l2_pix_format *src)
{
	pix->width = ALIGN(src->width, 16);
	pix->height = ALIGN(src->height, 16);
	pix->bytesperline = pix->width;
	pix->sizeimage = pix->width * pix->height * 3 / 2;
	pix->pixelformat = V4L2_PIX_FMT_NV12;
	pix->field = V4L2_FIELD_NONE;
	pix->colorspace = src->colorspace;
	pix->xfer_func = src->xfer_func;
	pix->ycbcr_enc = src->ycbcr_enc;
	pix->quantization = src->quantization;
}

static int jpeg_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct jpeg_ctx *ctx = to_ctx(file);

	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		if (f->fmt.pix.colorspace == V4L2_COLORSPACE_DEFAULT)
			f->fmt.pix.colorspace = V4L2_COLORSPACE_JPEG;
		if (ctx->decode)
			jpeg_fill_stream(&f->fmt.pix);
		else
			jpeg_fill_src(&f->fmt.pix);
	} else if (ctx->decode) {
		jpeg_fill_picture(&f->fmt.pix, &ctx->pix[JPEG_SRC]);
	} else {
		jpeg_fill_dst(&f->fmt.pix, &ctx->pix[JPEG_SRC]);
	}

	return 0;
}

static int jpeg_s_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct jpeg_ctx *ctx = to_ctx(file);
	struct v4l2_pix_format *dst = &ctx->pix[JPEG_DST];

	if (vb2_is_busy(v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type)))
		return -EBUSY;
	/* the picture's size is the source's */
	if (V4L2_TYPE_IS_OUTPUT(f->type) &&
	    vb2_is_busy(v4l2_m2m_get_dst_vq(ctx->fh.m2m_ctx)))
		return -EBUSY;

	jpeg_try_fmt(file, priv, f);
	*jpeg_pix(ctx, f->type) = f->fmt.pix;
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		dst->sizeimage = 0;
		if (ctx->decode)
			jpeg_fill_picture(dst, &f->fmt.pix);
		else
			jpeg_fill_dst(dst, &f->fmt.pix);
	}

	return 0;
}

static int jpeg_g_selection(struct file *file, void *priv,
			    struct v4l2_selection *sel)
{
	struct jpeg_ctx *ctx = to_ctx(file);
	struct v4l2_pix_format *pix;

	if (!ctx->decode || sel->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
		return -EINVAL;

	switch (sel->target) {
	case V4L2_SEL_TGT_COMPOSE:
	case V4L2_SEL_TGT_COMPOSE_DEFAULT:
		pix = &ctx->pix[JPEG_SRC];
		break;
	case V4L2_SEL_TGT_COMPOSE_BOUNDS:
	case V4L2_SEL_TGT_COMPOSE_PADDED:
		pix = &ctx->pix[JPEG_DST];
		break;
	default:
		return -EINVAL;
	}
	sel->r = (struct v4l2_rect) {
		.width = pix->width, .height = pix->height,
	};

	return 0;
}

static const struct v4l2_ioctl_ops jpeg_ioctl_ops = {
	.vidioc_querycap = jpeg_querycap,
	.vidioc_enum_fmt_vid_cap = jpeg_enum_fmt,
	.vidioc_enum_fmt_vid_out = jpeg_enum_fmt,
	.vidioc_enum_framesizes = jpeg_enum_framesizes,
	.vidioc_g_fmt_vid_cap = jpeg_g_fmt,
	.vidioc_g_fmt_vid_out = jpeg_g_fmt,
	.vidioc_try_fmt_vid_cap = jpeg_try_fmt,
	.vidioc_try_fmt_vid_out = jpeg_try_fmt,
	.vidioc_s_fmt_vid_cap = jpeg_s_fmt,
	.vidioc_s_fmt_vid_out = jpeg_s_fmt,
	.vidioc_g_selection = jpeg_g_selection,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static int jpeg_buf_prepare(struct vb2_buffer *vb)
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	struct v4l2_pix_format *pix = jpeg_pix(ctx, vb->vb2_queue->type);
	unsigned int i, stride = pix->bytesperline;
	u8 *end;

	if (vb2_plane_size(vb, 0) < pix->sizeimage)
		return -EINVAL;
	to_vb2_v4l2_buffer(vb)->field = V4L2_FIELD_NONE;
	if (!V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type) || ctx->decode ||
	    pix->height % 16 == 0)
		return 0;

	/* keep the lines past the picture from showing in its last ones */
	end = vb2_plane_vaddr(vb, 0);
	if (end) {
		end += stride * (pix->height + pix->height / 2);
		for (i = 0; i < (16 - pix->height % 16) / 2; i++)
			memcpy(end + i * stride, end - stride, stride);
	}

	return 0;
}

static void jpeg_return_buffers(struct jpeg_ctx *ctx, struct vb2_queue *vq,
				enum vb2_buffer_state state)
{
	struct vb2_v4l2_buffer *vbuf;

	for (;;) {
		vbuf = V4L2_TYPE_IS_OUTPUT(vq->type) ?
		       v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx) :
		       v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!vbuf)
			break;
		v4l2_m2m_buf_done(vbuf, state);
	}
}

static int jpeg_start_streaming(struct vb2_queue *vq, unsigned int count)
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vq);
	struct v4l2_pix_format *pix = &ctx->pix[JPEG_SRC];

	if (!V4L2_TYPE_IS_OUTPUT(vq->type))
		return 0;

	/* a file to decode tells how much it needs */
	if (ctx->decode)
		return 0;

	if (jpeg_alloc_stream(ctx, DIV_ROUND_UP(pix->width, 16) *
				   DIV_ROUND_UP(pix->height, 16) *
				   JPEG_MB_BYTES))
		return 0;

	jpeg_return_buffers(ctx, vq, VB2_BUF_STATE_QUEUED);

	return -ENOMEM;
}

static void jpeg_stop_streaming(struct vb2_queue *vq)
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vq);

	jpeg_return_buffers(ctx, vq, VB2_BUF_STATE_ERROR);
	ctx->sequence = 0;
	if (V4L2_TYPE_IS_OUTPUT(vq->type))
		jpeg_free_stream(ctx);
}

static int jpeg_queue_setup(struct vb2_queue *vq, unsigned int *nbuffers,
			      unsigned int *nplanes, unsigned int sizes[],
			      struct device *alloc_devs[])
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vq);
	u32 size = jpeg_pix(ctx, vq->type)->sizeimage;

	if (*nplanes)
		return sizes[0] < size ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = size;

	return 0;
}

static void jpeg_buf_queue(struct vb2_buffer *vb)
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static const struct vb2_ops jpeg_qops = {
	.queue_setup = jpeg_queue_setup,
	.buf_prepare = jpeg_buf_prepare,
	.buf_queue = jpeg_buf_queue,
	.start_streaming = jpeg_start_streaming,
	.stop_streaming = jpeg_stop_streaming,
};

static int jpeg_queue_init(void *priv, struct vb2_queue *src_vq,
			     struct vb2_queue *dst_vq)
{
	struct jpeg_ctx *ctx = priv;
	struct vb2_queue *vqs[2] = { src_vq, dst_vq };
	unsigned int i;
	int ret;

	src_vq->type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	dst_vq->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	for (i = 0; i < 2; i++) {
		vqs[i]->io_modes = VB2_MMAP | VB2_DMABUF;
		vqs[i]->drv_priv = ctx;
		vqs[i]->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
		vqs[i]->ops = &jpeg_qops;
		vqs[i]->mem_ops = &vb2_dma_contig_memops;
		vqs[i]->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
		vqs[i]->dev = ctx->jpeg->dev;
		vqs[i]->lock = &ctx->jpeg->lock;
		ret = vb2_queue_init(vqs[i]);
		if (ret)
			return ret;
	}

	return 0;
}

static int jpeg_open(struct file *file)
{
	struct jpeg *jpeg = video_drvdata(file);
	struct v4l2_pix_format *pix;
	struct jpeg_ctx *ctx;
	int ret;

	ctx = kzalloc_obj(*ctx);
	if (!ctx)
		return -ENOMEM;
	ctx->jpeg = jpeg;
	ctx->decode = video_devdata(file) == &jpeg->vdev[JPEG_DECODER];
	pix = &ctx->pix[JPEG_SRC];
	pix->width = 1280;
	pix->height = 720;
	pix->colorspace = V4L2_COLORSPACE_JPEG;
	if (ctx->decode) {
		jpeg_fill_stream(pix);
		jpeg_fill_picture(&ctx->pix[JPEG_DST], pix);
	} else {
		jpeg_fill_src(pix);
		jpeg_fill_dst(&ctx->pix[JPEG_DST], pix);
	}

	ret = clk_bulk_prepare_enable(jpeg->num_clks, jpeg->clks);
	if (ret)
		goto err_free;
	v4l2_fh_init(&ctx->fh, video_devdata(file));
	v4l2_ctrl_handler_init(&ctx->ctrls, 1);
	if (!ctx->decode)
		ctx->quality = v4l2_ctrl_new_std(&ctx->ctrls, NULL,
				V4L2_CID_JPEG_COMPRESSION_QUALITY,
				1, 100, 1, JPEG_QUALITY);
	ret = ctx->ctrls.error;
	if (ret)
		goto err_ctrls;
	ctx->fh.ctrl_handler = &ctx->ctrls;
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(jpeg->m2m_dev, ctx,
					    jpeg_queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto err_ctrls;
	}
	v4l2_fh_add(&ctx->fh, file);

	return 0;

err_ctrls:
	v4l2_ctrl_handler_free(&ctx->ctrls);
	v4l2_fh_exit(&ctx->fh);
	clk_bulk_disable_unprepare(jpeg->num_clks, jpeg->clks);
err_free:
	kfree(ctx);
	return ret;
}

static int jpeg_release(struct file *file)
{
	struct jpeg_ctx *ctx = to_ctx(file);
	struct jpeg *jpeg = ctx->jpeg;

	mutex_lock(&jpeg->lock);
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	mutex_unlock(&jpeg->lock);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_ctrl_handler_free(&ctx->ctrls);
	v4l2_fh_exit(&ctx->fh);
	clk_bulk_disable_unprepare(jpeg->num_clks, jpeg->clks);
	kfree(ctx);

	return 0;
}

static const struct v4l2_file_operations jpeg_fops = {
	.owner = THIS_MODULE,
	.open = jpeg_open,
	.release = jpeg_release,
	.poll = v4l2_m2m_fop_poll,
	.unlocked_ioctl = video_ioctl2,
	.mmap = v4l2_m2m_fop_mmap,
};

static int jpeg_register(struct jpeg *jpeg, unsigned int i, const char *name)
{
	struct video_device *vdev = &jpeg->vdev[i];

	strscpy(vdev->name, name, sizeof(vdev->name));
	vdev->fops = &jpeg_fops;
	vdev->ioctl_ops = &jpeg_ioctl_ops;
	vdev->release = video_device_release_empty;
	vdev->lock = &jpeg->lock;
	vdev->vfl_dir = VFL_DIR_M2M;
	vdev->v4l2_dev = &jpeg->v4l2_dev;
	vdev->device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	video_set_drvdata(vdev, jpeg);

	return video_register_device(vdev, VFL_TYPE_VIDEO, -1);
}

static int jpeg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct jpeg *jpeg;
	int ret, irq;

	jpeg = devm_kzalloc(dev, sizeof(*jpeg), GFP_KERNEL);
	if (!jpeg)
		return -ENOMEM;
	jpeg->dev = dev;
	mutex_init(&jpeg->lock);
	spin_lock_init(&jpeg->busy_lock);
	INIT_DELAYED_WORK(&jpeg->timeout, jpeg_timeout);

	jpeg->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(jpeg->base))
		return PTR_ERR(jpeg->base);
	jpeg->sram = res->start + JPEG_SRAM;
	jpeg->num_clks = devm_clk_bulk_get_all(dev, &jpeg->clks);
	if (jpeg->num_clks < 0)
		return dev_err_probe(dev, jpeg->num_clks, "no clocks\n");
	jpeg->cgu = syscon_regmap_lookup_by_phandle(dev->of_node,
						    "ingenic,cgu");
	if (IS_ERR(jpeg->cgu))
		return dev_err_probe(dev, PTR_ERR(jpeg->cgu), "no CGU\n");
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_request_threaded_irq(dev, irq, jpeg_irq, jpeg_irq_thread,
					IRQF_ONESHOT, dev_name(dev), jpeg);
	if (ret)
		return ret;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	vb2_dma_contig_set_max_seg_size(dev, DMA_BIT_MASK(32));
	jpeg->chain = dmam_alloc_coherent(dev, CHAIN_SIZE, &jpeg->chain_dma,
					  GFP_KERNEL);
	if (!jpeg->chain)
		return -ENOMEM;
	jpeg_init_huffman(jpeg);

	ret = v4l2_device_register(dev, &jpeg->v4l2_dev);
	if (ret)
		return ret;
	jpeg->m2m_dev = v4l2_m2m_init(&jpeg_m2m_ops);
	if (IS_ERR(jpeg->m2m_dev)) {
		ret = PTR_ERR(jpeg->m2m_dev);
		goto err_v4l2;
	}

	platform_set_drvdata(pdev, jpeg);
	ret = jpeg_register(jpeg, JPEG_ENCODER, "Ingenic A1 JPEG encoder");
	if (ret)
		goto err_m2m;
	if (decode) {
		ret = jpeg_register(jpeg, JPEG_DECODER,
				    "Ingenic A1 JPEG decoder");
		if (ret)
			goto err_encoder;
	}

	return 0;

err_encoder:
	video_unregister_device(&jpeg->vdev[JPEG_ENCODER]);
err_m2m:
	v4l2_m2m_release(jpeg->m2m_dev);
err_v4l2:
	v4l2_device_unregister(&jpeg->v4l2_dev);
	return ret;
}

static void jpeg_remove(struct platform_device *pdev)
{
	struct jpeg *jpeg = platform_get_drvdata(pdev);

	if (decode)
		video_unregister_device(&jpeg->vdev[JPEG_DECODER]);
	video_unregister_device(&jpeg->vdev[JPEG_ENCODER]);
	cancel_delayed_work_sync(&jpeg->timeout);
	v4l2_m2m_release(jpeg->m2m_dev);
	v4l2_device_unregister(&jpeg->v4l2_dev);
}

static const struct of_device_id jpeg_of_match[] = {
	{ .compatible = "ingenic,a1-jpeg" },
	{ }
};
MODULE_DEVICE_TABLE(of, jpeg_of_match);

static struct platform_driver jpeg_driver = {
	.probe = jpeg_probe,
	.remove = jpeg_remove,
	.driver = {
		.name = "jpeg-a1",
		.of_match_table = jpeg_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(jpeg_driver);

MODULE_DESCRIPTION("Ingenic A1 JPEG encoder and decoder");
MODULE_LICENSE("GPL");
