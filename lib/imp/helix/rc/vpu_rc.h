/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder (T21, T23): QP of each picture and the
 * parameters of the unit that follow from it.  No hardware, no threads.
 *
 *	rc_setup()		at the start and after every change of settings
 *	rc_frame_start()	before a picture
 *	rc_frame_end()		after it; 1: the slice was changed, encode again
 *	rc_free()
 */
#ifndef VPU_RC_H
#define VPU_RC_H

#include <stdint.h>
#include "helix_list.h"
#include "rc_cfg.h"

/* Motion classes of the picture's blocks, made by the noise filter of the ISP. */
struct rc_motion {
	uint32_t width, height;
	uint32_t r8;
	uint8_t r12, block, r14, r15;	/* size of a block in pixels, 0: 1 */
	uint32_t r16;
	uint32_t stride;		/* bytes */
	const uint16_t *map;		/* bits 3:0: 0 none, 1 little, more */
};

/* Where the unit's tables lie in the work buffer of a picture, as the original has it. */
enum rc_work {
	RC_WORK_MB_QP = 0x8000,		/* 30044 */
	RC_WORK_ROW_IN = 0x18000,	/* 30048 */
	RC_WORK_4C = 0x38000,		/* 3004c, use unknown */
	RC_WORK_MOTION = 0xb8000,	/* 30050 */
	RC_WORK_54 = 0xd8000,		/* 30054, use unknown */
	RC_WORK_STILL = 0x158000,	/* 30058 */
};

struct rc_frame {
	int intra;			/* an I picture is due */
	const struct rc_motion *motion;	/* or NULL */
	uint8_t *work;			/* work buffer of this picture, for the unit */
};

struct rc_stats {
	uint32_t bits;
	uint32_t ac_luma, ac_chroma;	/* sums over the blocks counted in ac_count */
	uint32_t ac_count;		/* chroma << 16 | luma */
	uint32_t residual;
	uint32_t coded;			/* macroblocks, weighted by the sort of block */
	uint32_t texture[4];		/* macroblocks by texture, two classes a word */
};

enum rc_pic {
	RC_PIC_P = 0, RC_PIC_I = 2,
	RC_PIC_ANCHOR = 6		/* smart mode: P picture that begins a GOP */
};

/* What the last pictures showed; decided per P picture. */
enum rc_scene {
	RC_SLIGHT, RC_STILL,
	RC_SETTLED,			/* still again after motion */
	RC_JUMP,			/* sudden change */
	RC_MOTION, RC_STRONG
};

struct rc {
	/* settings */
	enum rc_mode mode;
	int width, height, mb_w, mb_h, pixels, mbs;
	int gop, fps_num, fps_den, gop_sec, stat_sec;
	int rate, rate_max;		/* bits per second */
	int rate_class;			/* 0 to 2: rate for the picture size */
	int quality;
	int8_t qp_i, qp_p, qp_first, qp_min, qp_max, qp_min_i, i_bias;
	uint8_t old_min_i;	/* lowest QP of I pictures left by the mode before */
	int8_t i_step, p_step;
	int tries_max;
	uint32_t super_i, super_p;
	uint8_t super_i_only;
	uint8_t by_motion;		/* scenes from rc_frame.motion */

	/* the picture */
	unsigned frames;
	int type, prev_type;
	int pos;			/* in the GOP */
	int from_anchor;
	int8_t qp;
	int target;			/* bits */
	int tries;
	const uint32_t *motion_out;	/* the unit's motion table of the last picture */
	const uint32_t *motion_in;	/* read for this one, also when it is encoded again */

	/* the pictures before */
	int8_t last_qp, last_i_qp, last_p_qp;
	int8_t last_key_qp;		/* I or anchor */
	int last_i_bits, last_p_bits;
	int16_t p_ratio;		/* percent: target to last P picture */
	uint8_t ratio_low, ratio_high;	/* outside of these the QP moves */
	int8_t qp_level;
	uint32_t ac_luma, ac_chroma, ac_count;
	uint32_t residual, coded, texture[4];

	/* scenes */
	int scene, prev_scene;
	int8_t motion_scene;
	int8_t still_run, motion_run;
	int8_t *scenes;			/* of the GOP */
	unsigned scenes_len;

	/* GOP */
	int gop_bits, gop_min, gop_max;	/* to spend in a GOP */
	int gop_used;
	int gops, gops_left;		/* in the statistics time */
	float p_qp_sum, p_qp_weight;
	int p_qp;			/* mean, weighted to the last ones */
	int ip_ratio;			/* tenths: I picture to mean P picture */
	float i_share;			/* I picture in mean pictures */
	int i_min, i_max;

	/* budget of the statistics time */
	int time_frames, time_bits, time_limit, time_used;
	int gops_used;
	int p_left;
	int avg;			/* bits per picture */
	int left;
	int slack;			/* bits the encoder may be ahead */
	int debt, debt_goal, debt_step;

	/* bits per pixel -> lambda -> QP */
	float alpha, beta, lambda;
};

/*
 * 0, or -1 without memory, then nothing has changed.  The first call wants a
 * zeroed struct rc, later ones the same struct: a little of it stays.
 */
int rc_setup(struct rc *rc, const struct rc_cfg *cfg);
/*
 * Fills all of the slice but the addresses, "raw" and "share".  The first
 * picture after rc_setup() leaves the parameters by texture and of the row
 * control as they are, so pass the slice of the picture before, zeroed once.
 */
void rc_frame_start(struct rc *rc, const struct rc_frame *f, struct h264_slice *s);
/*
 * 1: too large; the slice is filled anew with a higher QP, encode again and
 * call again.  Who keeps the picture instead goes on with rc_frame_start().
 */
int rc_frame_end(struct rc *rc, const struct rc_stats *st, struct h264_slice *s);
void rc_free(struct rc *rc);

#endif /* VPU_RC_H */
