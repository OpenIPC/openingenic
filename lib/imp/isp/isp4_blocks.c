// SPDX-License-Identifier: MIT
/* T40 and T41: lines, frames and masks that the ISP draws. */
#include <string.h>

#include "isp4.h"
#include "isp_convert.h"

/*
 * The driver only has YUV, so the colour that the user gave is changed to it
 * in the caller's struct, and kept here for the getters.
 */

#define RUNNING		(ISP_ARG | ISP_TUNING | ISP_RUNNING)

static void color_to_yuv(struct isp_color *color)
{
	struct isp_rgb_yuv yuv = isp_rgb_to_yuv(color->rgb);

	memcpy(color->yuv, yuv.c, sizeof(yuv.c));
}

static int block_ctrl(int sensor, int dir, uint32_t cid, void *attr, const char *what,
		      const char *func, int line)
{
	if (!isp_tuning_ptr(sensor, dir, cid, attr))
		return 0;
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_TUNING_IOCTL,
			   "MSG: ioctl IMAGE_TUNING_CID_%s!\n", what);
}

#define BLOCK_SET(cid, attr, what)						\
	block_ctrl(sensor, TUNING_SET, cid, attr, what, __func__, __LINE__)
#define BLOCK_GET(cid, attr, what)						\
	block_ctrl(sensor, TUNING_GET, cid, attr, what, __func__, __LINE__)

#define DRAW_KINDS	3	/* line, frame, window */

#ifdef CHIP_T41

_Static_assert(sizeof(struct isp_mask_block) == 24, "IMPISPMaskBlockAttr");
_Static_assert(sizeof(struct isp_draw_block) == 32, "IMPISPDrawBlockAttr");

int IMP_ISP_Tuning_SetDrawBlock(int sensor, struct isp_draw_block *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (attr->type >= 0 && attr->type < DRAW_KINDS && attr->enable && !attr->is_yuv)
		color_to_yuv(&attr->color);
	ret = BLOCK_SET(CID_DRAW, attr, "DRAW_ATTR");
	/* the original also keeps what the driver refused */
	if (!ret)
		gISPdev->tuning->draw = *attr;
	return ret;
}

/* there is one place, for the last block set; it is given back as block 0 */
int IMP_ISP_Tuning_GetDrawBlock(int sensor, struct isp_draw_block *attr)
{
	struct isp_draw_block set = { 0 };
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (!ret)
		ret = BLOCK_GET(CID_DRAW, attr, "DRAW_ATTR");
	if (ret)
		return ret;
	/* the original reads behind its tuning struct for the others */
	if (!attr->index)
		set = gISPdev->tuning->draw;
	attr->is_yuv = set.is_yuv;
	memcpy(attr->color.rgb, set.color.rgb, sizeof(set.color.rgb));
	return 0;
}

/* The product, as the original has it: some blocks share a place. */
static struct isp_mask_block *mask_place(const struct isp_mask_block *attr)
{
	unsigned int i = attr->channel * attr->index;

	return i < sizeof(gISPdev->tuning->mask) / sizeof(gISPdev->tuning->mask[0]) ?
	       &gISPdev->tuning->mask[i] : NULL;
}

int IMP_ISP_Tuning_SetMaskBlock(int sensor, struct isp_mask_block *attr)
{
	struct isp_mask_block *place;
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (attr->enable && !attr->is_yuv)
		color_to_yuv(&attr->color);
	ret = BLOCK_SET(CID_MASK, attr, "MASK_BLOCK_ATTR");
	place = mask_place(attr);
	if (!ret && place)
		*place = *attr;
	return ret;
}

int IMP_ISP_Tuning_GetMaskBlock(int sensor, struct isp_mask_block *attr)
{
	struct isp_mask_block set = { 0 }, *place;
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (!ret)
		ret = BLOCK_GET(CID_MASK, attr, "MASK_BLOCK_ATTR");
	if (ret)
		return ret;
	place = mask_place(attr);
	if (place)
		set = *place;
	attr->is_yuv = set.is_yuv;
	memcpy(attr->color.rgb, set.color.rgb, sizeof(set.color.rgb));
	return 0;
}

#else /* CHIP_T40: all blocks of all channels at once */

_Static_assert(sizeof(struct isp_draw_unit) == 28, "IMPISPDrawUnitAttr");
_Static_assert(sizeof(struct isp_mask_unit) == 24, "IMPISP_MASK_BLOCK_PAR");

int IMP_ISP_SetDrawAttr(int sensor, struct isp_draw_unit *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING | ISP_OWN);

	if (ret)
		return ret;
	for (int i = 0; i < ISP_DRAWS; i++)
		if (attr[i].type >= 0 && attr[i].type < DRAW_KINDS &&
		    attr[i].enable && !attr[i].is_yuv)
			color_to_yuv(&attr[i].color);
	ret = BLOCK_SET(CID_DRAW, attr, "DRAW_ATTR");
	/* the original also keeps what the driver refused */
	if (!ret)
		memcpy(gISPdev->tuning->draw[sensor], attr, sizeof(gISPdev->tuning->draw[sensor]));
	return ret;
}

int IMP_ISP_GetDrawAttr(int sensor, struct isp_draw_unit *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING | ISP_OWN);

	if (!ret)
		ret = BLOCK_GET(CID_DRAW, attr, "DRAW_ATTR");
	if (ret)
		return ret;
	for (int i = 0; i < ISP_DRAWS; i++) {
		const struct isp_draw_unit *set = &gISPdev->tuning->draw[sensor][i];

		attr[i].is_yuv = set->is_yuv;
		/* else the original writes to the block before, or to nowhere */
		if (attr[i].type >= 0 && attr[i].type < DRAW_KINDS)
			memcpy(attr[i].color.rgb, set->color.rgb, sizeof(set->color.rgb));
	}
	return 0;
}

int IMP_ISP_Tuning_SetMask(int sensor, struct isp_mask_unit *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING | ISP_OWN);

	if (ret)
		return ret;
	for (int i = 0; i < ISP_MASKS; i++)
		if (attr[i].enable && !attr[i].is_yuv)
			color_to_yuv(&attr[i].color);
	ret = BLOCK_SET(CID_MASK, attr, "MASK_CONTROL");
	if (!ret)
		memcpy(gISPdev->tuning->mask[sensor], attr, sizeof(gISPdev->tuning->mask[sensor]));
	return ret;
}

int IMP_ISP_Tuning_GetMask(int sensor, struct isp_mask_unit *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING | ISP_OWN);

	if (!ret)
		ret = BLOCK_GET(CID_MASK, attr, "MASK_CONTROL");
	if (ret)
		return ret;
	for (int i = 0; i < ISP_MASKS; i++) {
		const struct isp_mask_unit *set = &gISPdev->tuning->mask[sensor][i];

		attr[i].is_yuv = set->is_yuv;
		memcpy(attr[i].color.rgb, set->color.rgb, sizeof(set->color.rgb));
	}
	return 0;
}
#endif
