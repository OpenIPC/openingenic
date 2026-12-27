// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Ingenic A1 JPEG encoder (HELIX)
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
#define JPGC_TRIG_ENCODE		0x7
#define JPGC_CTRL			0xe0004
#define JPGC_CTRL_OPEN			0x1
#define JPGC_CTRL_ENCODE		0xa0121
#define JPGC_STATUS			0xe0008
#define JPGC_STATUS_END			BIT(31)
#define JPGC_STATUS_BYTES		GENMASK(23, 0)
#define JPGC_STREAM			0xe000c
#define JPGC_WORK			0xe0010
#define JPGC_MCUS			0xe0028
#define JPGC_RESTART			0xe002c
#define JPGC_COMP(n)			(0xe0030 + (n) * 4)
#define JPGC_COMP_LUMA			0x30
#define JPGC_COMP_CHROMA		0x07
#define JPGC_BURST			0xe0068
#define JPGC_BURST_ENCODE		0x400000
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

#define JPEG_MIN			16
#define JPEG_MAX			4096
#define JPEG_STRIDE_ALIGN		16
#define JPEG_HEADER_SIZE		623
#define JPEG_QUALITY			80
#define JPEG_MIN_QUANT			2
/* no macroblock gets larger with quantisers of JPEG_MIN_QUANT and up */
#define JPEG_MB_BYTES			768
#define JPEG_TIMEOUT			msecs_to_jiffies(500)

enum { JPEG_SRC, JPEG_DST };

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

struct jpeg {
	struct device *dev;
	void __iomem *base;
	u32 sram;
	struct regmap *cgu;
	struct clk_bulk_data *clks;
	int num_clks;
	struct v4l2_device v4l2_dev;
	struct video_device vdev;
	struct v4l2_m2m_dev *m2m_dev;
	struct mutex lock;
	struct delayed_work timeout;
	bool busy;
	spinlock_t busy_lock;
	u32 status;
	__le32 *chain;
	dma_addr_t chain_dma;
	u32 huff[HUFF_WORDS];
};

struct jpeg_ctx {
	struct v4l2_fh fh;
	struct jpeg *jpeg;
	struct v4l2_pix_format pix[2];
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *quality;
	u8 quant[2][64];
	void *stream;
	dma_addr_t stream_dma;
	size_t stream_size;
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

static void jpeg_device_run(void *priv)
{
	struct jpeg_ctx *ctx = priv;
	struct jpeg *jpeg = ctx->jpeg;
	struct v4l2_pix_format *pix = &ctx->pix[JPEG_SRC];
	u32 mbw = DIV_ROUND_UP(pix->width, 16);
	u32 mbh = DIV_ROUND_UP(pix->height, 16);
	__le32 *p = jpeg->chain;
	unsigned long flags;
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
	p = jpeg_chain(p, JPGC_TRIG, JPGC_TRIG_ENCODE);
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

	jpeg_reset(jpeg);
	spin_lock_irqsave(&jpeg->busy_lock, flags);
	jpeg->busy = true;
	writel(SCH_CTRL_FAST_AXI | SCH_CTRL_IRQ_RES | SCH_CTRL_IRQ_CHAIN |
	       SCH_CTRL_IRQ_STREAM | SCH_CTRL_IRQ_END, jpeg->base + SCH_CTRL);
	writel(jpeg->chain_dma | SCH_CHAIN_RUN, jpeg->base + SCH_CHAIN);
	spin_unlock_irqrestore(&jpeg->busy_lock, flags);

	schedule_delayed_work(&jpeg->timeout, JPEG_TIMEOUT);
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

static void jpeg_finish(struct jpeg *jpeg, size_t len)
{
	struct jpeg_ctx *ctx = v4l2_m2m_get_curr_priv(jpeg->m2m_dev);
	enum vb2_buffer_state state = VB2_BUF_STATE_DONE;
	struct vb2_v4l2_buffer *src, *dst;

	if (!ctx)
		return;

	src = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
	if (!jpeg_write_picture(ctx, &dst->vb2_buf, len)) {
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

	cancel_delayed_work_sync(&jpeg->timeout);
	writel(val & ~JPGC_STATUS_END, jpeg->base + JPGC_STATUS);
	if ((jpeg->status & done) != done) {
		dev_err(jpeg->dev, "failed, status %#x\n", jpeg->status);
		val = 0;
	}
	jpeg_finish(jpeg, val & JPGC_STATUS_BYTES);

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
	jpeg_finish(jpeg, 0);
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
	strscpy(cap->card, "Ingenic A1 JPEG encoder", sizeof(cap->card));

	return 0;
}

static int jpeg_enum_fmt(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	if (f->index)
		return -EINVAL;
	f->pixelformat = V4L2_TYPE_IS_OUTPUT(f->type) ? V4L2_PIX_FMT_NV12 :
							V4L2_PIX_FMT_JPEG;

	return 0;
}

static int jpeg_enum_framesizes(struct file *file, void *priv,
				struct v4l2_frmsizeenum *fsize)
{
	if (fsize->index || (fsize->pixel_format != V4L2_PIX_FMT_NV12 &&
			     fsize->pixel_format != V4L2_PIX_FMT_JPEG))
		return -EINVAL;
	fsize->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fsize->stepwise.min_width = JPEG_MIN;
	fsize->stepwise.max_width = JPEG_MAX;
	fsize->stepwise.step_width = 2;
	fsize->stepwise.min_height = JPEG_MIN;
	fsize->stepwise.max_height = JPEG_MAX;
	fsize->stepwise.step_height = 2;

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

static int jpeg_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		if (f->fmt.pix.colorspace == V4L2_COLORSPACE_DEFAULT)
			f->fmt.pix.colorspace = V4L2_COLORSPACE_JPEG;
		jpeg_fill_src(&f->fmt.pix);
	} else {
		jpeg_fill_dst(&f->fmt.pix, &to_ctx(file)->pix[JPEG_SRC]);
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
		jpeg_fill_dst(dst, &f->fmt.pix);
	}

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
	if (!V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type) || pix->height % 16 == 0)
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

	ctx->stream_size = DIV_ROUND_UP(pix->width, 16) *
			   DIV_ROUND_UP(pix->height, 16) * JPEG_MB_BYTES;
	ctx->stream = dma_alloc_noncoherent(ctx->jpeg->dev, ctx->stream_size,
					    &ctx->stream_dma, DMA_FROM_DEVICE,
					    GFP_KERNEL);
	if (ctx->stream)
		return 0;

	jpeg_return_buffers(ctx, vq, VB2_BUF_STATE_QUEUED);

	return -ENOMEM;
}

static void jpeg_stop_streaming(struct vb2_queue *vq)
{
	struct jpeg_ctx *ctx = vb2_get_drv_priv(vq);

	jpeg_return_buffers(ctx, vq, VB2_BUF_STATE_ERROR);
	ctx->sequence = 0;
	if (V4L2_TYPE_IS_OUTPUT(vq->type)) {
		dma_free_noncoherent(ctx->jpeg->dev, ctx->stream_size,
				     ctx->stream, ctx->stream_dma,
				     DMA_FROM_DEVICE);
		ctx->stream = NULL;
	}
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
	pix = &ctx->pix[JPEG_SRC];
	pix->width = 1280;
	pix->height = 720;
	pix->colorspace = V4L2_COLORSPACE_JPEG;
	jpeg_fill_src(pix);
	jpeg_fill_dst(&ctx->pix[JPEG_DST], pix);

	ret = clk_bulk_prepare_enable(jpeg->num_clks, jpeg->clks);
	if (ret)
		goto err_free;
	v4l2_fh_init(&ctx->fh, video_devdata(file));
	v4l2_ctrl_handler_init(&ctx->ctrls, 1);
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

	strscpy(jpeg->vdev.name, "jpeg-a1", sizeof(jpeg->vdev.name));
	jpeg->vdev.fops = &jpeg_fops;
	jpeg->vdev.ioctl_ops = &jpeg_ioctl_ops;
	jpeg->vdev.release = video_device_release_empty;
	jpeg->vdev.lock = &jpeg->lock;
	jpeg->vdev.vfl_dir = VFL_DIR_M2M;
	jpeg->vdev.v4l2_dev = &jpeg->v4l2_dev;
	jpeg->vdev.device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	video_set_drvdata(&jpeg->vdev, jpeg);
	platform_set_drvdata(pdev, jpeg);
	ret = video_register_device(&jpeg->vdev, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_m2m;

	return 0;

err_m2m:
	v4l2_m2m_release(jpeg->m2m_dev);
err_v4l2:
	v4l2_device_unregister(&jpeg->v4l2_dev);
	return ret;
}

static void jpeg_remove(struct platform_device *pdev)
{
	struct jpeg *jpeg = platform_get_drvdata(pdev);

	video_unregister_device(&jpeg->vdev);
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

MODULE_DESCRIPTION("Ingenic A1 JPEG encoder");
MODULE_LICENSE("GPL");
