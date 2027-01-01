/* SPDX-License-Identifier: MIT */
/* Between what the API has and what the drivers want: colours and matrices. */
#ifndef ISP_CONVERT_H
#define ISP_CONVERT_H

#include <stdint.h>

struct isp_rgb_yuv {
	uint8_t c[3];
};
static inline struct isp_rgb_yuv isp_rgb_to_yuv(const uint8_t *rgb)
{
	double r = rgb[0], g = rgb[1], b = rgb[2];
	struct isp_rgb_yuv yuv;

	yuv.c[0] = (unsigned int)(r * 0.299 + g * 0.587 + b * 0.114);
	yuv.c[1] = (unsigned int)(r * -0.168736 - g * 0.331264 + b * 0.5 + 128.0);
	yuv.c[2] = (unsigned int)(r * 0.5 - g * 0.418688 - b * 0.081312 + 128.0);
	return yuv;
}

/* IMPISPCCMAttr */
struct isp_ccm {
	int manual;
	int sat;
	float m[9];
};

struct isp_ccm_arg {
	int8_t manual;
	int8_t sat;
	uint32_t m[9];
};

#define CCM_ONE		1024
#define CCM_MASK	0x1fff
#define CCM_NEGATIVE	0x2000

/*
 * The driver wants a two's complement of 13 bits with a bit for the sign.
 * The original leaves the caller's matrix without its signs; so do we.
 */
static inline uint32_t ccm_to_reg(float *v)
{
	if (*v < -0.00001) {
		*v = -*v;
		return (-(int)(*v * CCM_ONE) & CCM_MASK) | CCM_NEGATIVE;
	}
	return (int)(*v * CCM_ONE) & CCM_MASK;
}

static inline float ccm_from_reg(uint32_t v)
{
	if (v & CCM_NEGATIVE)
		return -(float)(-v & CCM_MASK) / CCM_ONE;
	return (float)(int)v / CCM_ONE;
}
#endif
