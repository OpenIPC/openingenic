/* SPDX-License-Identifier: MIT */
/*
 * T30: the NCU, a unit between the ISP and the encoder that reduces the noise
 * over time.
 */
#ifndef NCU_H
#define NCU_H

#include <stdint.h>

/* for the ISP part; the picture is the one behind the ISP */
int ncu_hal_init(const char *sensor, int width, int height);
int ncu_hal_buf_size(void);
int ncu_hal_buf_init(uint32_t vaddr, uint32_t paddr, uint32_t size);
int ncu_ctrl_bypass(int on);
int ncu_ctrl_update(uint32_t gain);
int ncu_ctrl_update_mode(int night);

/* for the frame pools: the statistics that the NCU writes for each picture */
struct ncu_frame_info {
	int width, height;
	int r08;	/* left as it is */
	int block;	/* pixels */
	int stride;	/* bytes of a row of blocks */
	int size;	/* bytes of a picture */
	int r18;
};
int ncu_get_frame_info(struct ncu_frame_info *info);
/* 0 if there are some of this picture; copied only when g_frame_get_sta_flag is 1 */
int ncu_get_sta_data(int frame, void *stats);
extern int g_frame_get_sta_flag;

/* the values for the filter: ncu_filter.c */
enum {
	/* interpolated between nine gains */
	Y_CORNER_ADJ,
	Y_CORNER_LENGTH,
	Y_MV_THRES,
	Y_FUSION_MODE,
	Y_S_BLUR,
	Y_M_BLUR,
	Y_S_SUPPRESS,
	Y_S_SUPPRESS_SLOPE,
	Y_M_SUPPRESS,
	Y_M_SUPPRESS_SLOPE,
	Y_STA_9,		/* values without a known name: register and bit */
	Y_STA_2B0,
	Y_BLUR_WINDOW,
	BLOCK,			/* not interpolated */
	Y_STA_8,
	Y_BDV_X,
	STA_DIFF,
	STA_MV_NUM,
	Y_PSN_12,
	PSN_LOW,
	Y_PSN_LIMIT,
	Y_BDV_Y1,
	Y_BDV_Y0,
	Y_SE_10,		/* not interpolated */
	Y_SE_A,
	Y_SE_B,
	Y_SE_C,
	Y_SE_D,
	Y_SE_E,
	Y_BI_X0,
	UV_CORNER_ADJ,
	UV_CORNER_LENGTH,
	UV_MV_THRES,
	UV_S_BLUR,
	UV_M_BLUR,
	UV_STA_1,
	UV_STA_3EC,
	UV_STA_0,
	UV_BDV_X,
	UV_PSN_12,
	UV_PSN_LIMIT,
	UV_BDV_Y1,
	UV_BDV_Y0,
	NOT_USED,
	UV_SE_A,
	UV_SE_B,
	UV_SE_C,
	UV_SE_D,
	UV_SE_E,
	FALSE_COLOR,
	FALSE_COLOR_SLOPE,
	NCU_CURVES
};

#define NCU_GAINS	9

/* ncu_filter.flags; the ISP part reads the version and the mode in bits 16 to 31 */
#define NCU_FIXED	0x01	/* do not follow the gain */
#define NCU_LOG_VALUES	0x02
#define NCU_LOG_GAIN	0x04
#define NCU_START	0x08
#define NCU_SET_TOP	0x10

struct ncu_filter {
	uint32_t flags;
	uint32_t top;
	int32_t gain[NCU_GAINS];
	uint32_t top_9, top_11;		/* bits 9; 11, 14 and 15 of the top register */
	int32_t curve[NCU_CURVES][NCU_GAINS];
};
_Static_assert(sizeof(struct ncu_filter) == 0x760, "a part of the file");

uint32_t ncu_read(uint32_t reg);
void ncu_write(uint32_t reg, uint32_t value);
#define NCU_CTRL	0x04
#define NCU_UPDATE	0x0c
#define NCU_TOP		0x24
#define NCU_UPDATE_OFF	4	/* while the registers of the filter change */
#define NCU_UPDATE_ON	5

uint32_t ncu_filter_top(const struct ncu_filter *f, uint32_t old);
int ncu_filter_write(const struct ncu_filter *f, int gain, int width, int height);

#endif
