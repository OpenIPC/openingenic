// SPDX-License-Identifier: MIT
/* T23: pictures, lines, frames and masks that the ISP draws, one at a time. */
#include <string.h>

#include "isp.h"
#include "isp_convert.h"

#ifdef ISP_HAS_BLOCKS

#define ERR_IOCTL	0x1006

_Static_assert(sizeof(struct isp_mask_block) == 24, "IMPISPMaskBlockAttr");
_Static_assert(sizeof(struct isp_draw_block) == 32, "IMPISPDrawBlockAttr");

static int block_ctrl(int dir, unsigned int cid, int sensor, void *attr, const char *what,
		      const char *func, int line)
{
	uint32_t val = (uintptr_t)attr;

	if (!isp_tuning_ctrl(gISPdev, dir, cid, sensor, &val))
		return 0;
	ISP_LOG_AT(LOG_ERROR, func, line, "ERR: [%s & %d]  CODE=%d", func, line, ERR_IOCTL);
	ISP_LOG_AT(LOG_ERROR, func, line, "MSG: ioctl IMAGE_TUNING_CID_%s_ATTR!\n", what);
	return 0xfffff000 | (ERR_IOCTL & 0xfff);
}

#define BLOCK(name, dir, cid, sensor, what)					\
int name(void *attr)								\
{										\
	if (isp_tuning_check(NULL, 0, __func__, __LINE__))			\
		return -1;							\
	return block_ctrl(dir, cid, sensor, attr, what, __func__, __LINE__);	\
}

BLOCK(IMP_ISP_Tuning_SetOSDAttr, TUNING_SET, CID_OSD_ATTR, 0, "OSD")
BLOCK(IMP_ISP_Tuning_SetOSDAttr_Sec, TUNING_SET, CID_OSD_ATTR, 1, "OSD")
BLOCK(IMP_ISP_Tuning_GetOSDAttr, TUNING_GET, CID_OSD_ATTR, 0, "OSD")
BLOCK(IMP_ISP_Tuning_GetOSDAttr_Sec, TUNING_GET, CID_OSD_ATTR, 1, "OSD")
BLOCK(IMP_ISP_Tuning_SetOSDBlock, TUNING_SET, CID_OSD_BLOCK, 0, "OSD_BLOCK")
BLOCK(IMP_ISP_Tuning_SetOSDBlock_Sec, TUNING_SET, CID_OSD_BLOCK, 1, "OSD_BLOCK")
BLOCK(IMP_ISP_Tuning_GetOSDBlock, TUNING_GET, CID_OSD_BLOCK, 0, "OSD_BLOCK")
BLOCK(IMP_ISP_Tuning_GetOSDBlock_Sec, TUNING_GET, CID_OSD_BLOCK, 1, "OSD_BLOCK")

static void color_to_yuv(struct isp_color *color)
{
	struct isp_rgb_yuv yuv = isp_rgb_to_yuv(color->rgb);

	memcpy(color->yuv, yuv.c, sizeof(yuv.c));
}

/*
 * The driver only has YUV, so the colour that the user gave is kept here. As
 * in the original there is one place, which every set of both sensors writes,
 * and only block 0 of the first sensor gets its RGB back from it; the others
 * read as RGB black.
 */
static int set_draw(int sensor, struct isp_draw_block *attr, const char *func, int line)
{
	int ret;

	/* the original reads through NULL */
	if (isp_tuning_check(attr, 1, func, line))
		return -1;
	if (attr->type >= 0 && attr->type <= 2 && attr->enable && !attr->is_yuv)
		color_to_yuv(&attr->color);
	ret = block_ctrl(TUNING_SET, CID_DRAW_BLOCK, sensor, attr, "DRAW", func, line);
	/* the original also keeps what the driver refused */
	if (!ret)
		gISPdev->tuning->draw = *attr;
	return ret;
}

static int get_draw(int sensor, struct isp_draw_block *attr, const char *func, int line)
{
	struct isp_draw_block set = { 0 };
	int ret;

	if (isp_tuning_check(NULL, 0, func, line))
		return -1;
	ret = block_ctrl(TUNING_GET, CID_DRAW_BLOCK, sensor, attr, "DRAW", func, line);
	if (ret)
		return ret;
	/* the original reads at the place of any number */
	if (!sensor && !attr->index)
		set = gISPdev->tuning->draw;
	attr->is_yuv = set.is_yuv;
	memcpy(attr->color.rgb, set.color.rgb, sizeof(set.color.rgb));
	return 0;
}

/* the original multiplies the two numbers, so some masks share a place; NULL: none */
static struct isp_mask_block *mask_place(const struct isp_mask_block *attr)
{
	unsigned int n = attr->channel * attr->index;

	return n < ISP_MASKS ? &gISPdev->tuning->mask[n] : NULL;
}

static int set_mask(int sensor, struct isp_mask_block *attr, const char *func, int line)
{
	struct isp_mask_block *place;
	int ret;

	/* the original reads through NULL */
	if (isp_tuning_check(attr, 1, func, line))
		return -1;
	if (attr->enable && !attr->is_yuv)
		color_to_yuv(&attr->color);
	ret = block_ctrl(TUNING_SET, CID_MASK_BLOCK, sensor, attr, "MASK_BLOCK", func, line);
	place = mask_place(attr);
	/* the original also keeps what the driver refused, and writes anywhere */
	if (!ret && place)
		*place = *attr;
	return ret;
}

static int get_mask(int sensor, struct isp_mask_block *attr, const char *func, int line)
{
	struct isp_mask_block set = { 0 };
	const struct isp_mask_block *place;
	int ret;

	if (isp_tuning_check(NULL, 0, func, line))
		return -1;
	ret = block_ctrl(TUNING_GET, CID_MASK_BLOCK, sensor, attr, "MASK_BLOCK", func, line);
	if (ret)
		return ret;
	place = mask_place(attr);
	if (place)
		set = *place;
	attr->is_yuv = set.is_yuv;
	memcpy(attr->color.rgb, set.color.rgb, sizeof(set.color.rgb));
	return 0;
}

#define BLOCK_KEPT(name, func, sensor, type)					\
int name(type *attr)								\
{										\
	return func(sensor, attr, __func__, __LINE__);				\
}

BLOCK_KEPT(IMP_ISP_Tuning_SetDrawBlock, set_draw, 0, struct isp_draw_block)
BLOCK_KEPT(IMP_ISP_Tuning_SetDrawBlock_Sec, set_draw, 1, struct isp_draw_block)
BLOCK_KEPT(IMP_ISP_Tuning_GetDrawBlock, get_draw, 0, struct isp_draw_block)
BLOCK_KEPT(IMP_ISP_Tuning_GetDrawBlock_Sec, get_draw, 1, struct isp_draw_block)
BLOCK_KEPT(IMP_ISP_Tuning_SetMaskBlock, set_mask, 0, struct isp_mask_block)
BLOCK_KEPT(IMP_ISP_Tuning_SetMaskBlock_Sec, set_mask, 1, struct isp_mask_block)
BLOCK_KEPT(IMP_ISP_Tuning_GetMaskBlock, get_mask, 0, struct isp_mask_block)
BLOCK_KEPT(IMP_ISP_Tuning_GetMaskBlock_Sec, get_mask, 1, struct isp_mask_block)
#endif
