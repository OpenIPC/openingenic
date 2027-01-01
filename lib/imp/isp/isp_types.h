/* SPDX-License-Identifier: MIT */
/* The log and the types that are the same for all chips. */
#ifndef ISP_TYPES_H
#define ISP_TYPES_H

#include <stdint.h>

#include "deps.h"

#define TAG "IMP-ISP"

#define ISP_LOG_AT(level, func, line, ...) \
	imp_log_fun(level, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, __VA_ARGS__)
#define ISP_LOG(level, ...) ISP_LOG_AT(level, __func__, __LINE__, __VA_ARGS__)
#define ISP_ERR(...) ISP_LOG(LOG_ERROR, __VA_ARGS__)

/* the user's exposure or white balance algorithm; the types are in imp_isp.h */
struct isp_algo_ops {
	void *priv;
	int (*open)(void *priv, void *init);
	void (*close)(void *priv);
	void (*handle)(void *priv, const void *info, void *attr);
	int (*notify)(void *priv, int event, void *data);
};

/* the colour of the user, and what the driver wants */
struct isp_color {
	uint8_t rgb[3];
	uint8_t yuv[3];
};

/* IMPISPMaskBlockAttr, IMPISPDrawBlockAttr */
struct isp_mask_block {
	uint8_t channel;
	uint8_t index;
	uint8_t enable;
	uint16_t top, left, width, height;
	int is_yuv;
	struct isp_color color;
};

struct isp_draw_block {
	uint8_t index;
	int type;		/* frame, corners or line */
	int is_yuv;
	uint8_t enable;
	uint16_t left, top, width, height;
	struct isp_color color;
	uint8_t line_width;
	uint8_t alpha;
	uint16_t extend;	/* only the corners have it */
};
#endif
