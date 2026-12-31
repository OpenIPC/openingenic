/*
 * Rate control and GOP management: what encfront/include leaves open - the exact call tables, the lists of
 * references and the hardware's rule tables. Layouts of libimp.so for T31 (1.1.6), T40 and T41.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_RC_TYPES_H
#define ENC_RC_TYPES_H
#include "enc_rc_chip.h"

#define RC_AT ENC_OFF
#define RC_SIZE ENC_SIZE

#define SLICE_GOLDEN 3			/* P picture of better quality that others refer to; only here */

#define SLICE_REPEAT 9			/* T41: nothing encoded, like AL_SLICE_SKIP (7) */

/* AL_TPictureInfo.uFlags, more */
#define PICT_FRAME 0x38			/* begin, end, last of its source picture */
#define PICT_USE_LT 0x40
#define PICT_IS_GOLDREF 0x80
#define GOP_FLAG_LOW_DELAY 8		/* AL_TGopParam.eMode, both low-delay modes */

/*
 * Members whose meaning rate control shows:
 * AL_TPictureInfo.uGopPos		index into the reference sets of the parameter set, -1 none
 * AL_TPictureInfo.uGopPosLowDelay	QP offset by the place in the GOP, signed
 * AL_TEncSliceStatus.uUnk14		bits of the residual
 * AL_TEncSliceStatus.uUnk60		sum of the squared errors of the luma samples
 */
static inline int pic_qp_offset(const AL_TPictureInfo *pic)
{
	return (int8_t)pic->uGopPosLowDelay;
}

/* QP limits by picture type: only T41 has more than one */
static inline const int16_t *rcp_min_qp(const AL_TRCParam *p)
{
#if RC_T41
	return p->iMinQP;
#else
	return &p->iMinQP;
#endif
}

static inline const int16_t *rcp_max_qp(const AL_TRCParam *p)
{
#if RC_T41
	return p->iMaxQP;
#else
	return &p->iMaxQP;
#endif
}

/* ---------------------------------------------------------------- rate control */
/*
 * Call table of one channel. The scheduler holds `mutex` around every call. T31 and T40 have the table at
 * the start of the context and pass that; T41 has it at the start of the private state and passes the
 * state. Callers use rc_call(ctx)->Slot(rc_self(ctx), ...).
 */
typedef struct AL_t_RateCtrl_Ctx AL_TRateCtrl_Ctx;
#if RC_T41
typedef void AL_TRateCtrl_Self;
#else
typedef AL_TRateCtrl_Ctx AL_TRateCtrl_Self;
#endif

struct rc_calls {
	void (*SetStreamInfo)(AL_TRateCtrl_Self *, int width, int height);
	void (*SetParam)(AL_TRateCtrl_Self *, const AL_TRCParam *, const AL_TGopParam *);
	/*
	 * result: 0 fine, > 0 filler bytes needed, < 0 too big, encode the picture as skipped.
	 * T31 learns from the picture in the same call; later that is Learn, with the result as the caller left it.
	 */
#if RC_T41
	/* limit_skips: allow uMaxConsecSkip of them, then report 0 */
	void (*CheckCompliance)(AL_TRateCtrl_Self *, const AL_TPictureInfo *, int bits, int limit_skips, int *result);
#else
	void (*CheckCompliance)(AL_TRateCtrl_Self *, const AL_TPictureInfo *, const AL_TEncSliceStatus *, int bits, int *result);
#endif
#if !RC_T31
	void (*Learn)(AL_TRateCtrl_Self *, const AL_TPictureInfo *, const AL_TEncSliceStatus *, int bits, const int *result);
#endif
	void (*Update)(AL_TRateCtrl_Self *, const AL_TPictureInfo *, const AL_TEncSliceStatus *, int bits, bool skipped, int filler_bits);
	void (*ChoosePictureQP)(AL_TRateCtrl_Self *, const AL_TPictureInfo *, int16_t *qp);
#if !RC_T41
	void (*GetBufferLevel)(AL_TRateCtrl_Self *, int *bits);
#endif
	void (*GetRemovalDelay)(AL_TRateCtrl_Self *, int *ticks);	/* 90 kHz */
#if RC_T41
	void (*ShiftInitialQP)(AL_TRateCtrl_Self *, int16_t offset);	/* these two: CBR and VBR family only */
	int (*GetInitialQP)(AL_TRateCtrl_Self *);
#else
	void (*GetBufferSpace)(AL_TRateCtrl_Self *, int *bits);
#endif
	void (*Deinit)(AL_TRateCtrl_Self *);		/* may be NULL */
};

#if RC_T41
struct AL_t_RateCtrl_Ctx {
	AL_TAllocator *allocator;
	void *mutex, *handle;
	void *state;					/* starts with struct rc_calls */
};
RC_SIZE(struct rc_calls, 0x28); RC_SIZE(AL_TRateCtrl_Ctx, 0x10);
static inline struct rc_calls *rc_call(AL_TRateCtrl_Ctx *ctx) { return ctx->state; }
static inline AL_TRateCtrl_Self *rc_self(AL_TRateCtrl_Ctx *ctx) { return ctx->state; }

struct rc_config {
	int codec;					/* 0 H.264, 1 H.265, 4 JPEG */
	bool limit_skips;				/* CBR: as the argument of CheckCompliance */
};
#else
struct AL_t_RateCtrl_Ctx {
	struct rc_calls call;
	AL_TAllocator *allocator;			/* 24, T40 28 */
	void *handle, *mutex, *state;
};
RC_AT(AL_TRateCtrl_Ctx, allocator, RC_T40 ? 0x28 : 0x24); RC_SIZE(AL_TRateCtrl_Ctx, RC_T40 ? 0x38 : 0x34);
static inline struct rc_calls *rc_call(AL_TRateCtrl_Ctx *ctx) { return &ctx->call; }
static inline AL_TRateCtrl_Self *rc_self(AL_TRateCtrl_Ctx *ctx) { return ctx; }
#if RC_T40
struct rc_config { uint8_t fine_qp; };
#endif
#endif

/* algorithm numbers of AL_RateCtrl_Init(); the scheduler translates AL_RC_* into them */
enum {
#if !RC_T31
	RC_ALGO_CBR = 1, RC_ALGO_VBR = 2, RC_ALGO_CONST_QP = 3, RC_ALGO_LOW_LATENCY = 4, RC_ALGO_BYPASS = 5,
	RC_ALGO_CAPPED_VBR = 6, RC_ALGO_CAPPED_QUALITY = 7,
#else
	RC_ALGO_CBR = 0, RC_ALGO_VBR = 1, RC_ALGO_CONST_QP = 2, RC_ALGO_TEST_RAMP = 3, RC_ALGO_LOW_LATENCY = 4,
	RC_ALGO_BYPASS = 5, RC_ALGO_TEST_FILLER = 6, RC_ALGO_CAPPED_VBR = 8, RC_ALGO_CAPPED_QUALITY = 9,
#endif
};

#if !RC_T31
bool AL_RateCtrl_Init(AL_TRateCtrl *, AL_TAllocator *, uint32_t algo, const struct rc_config *);
#else
bool AL_RateCtrl_Init(AL_TRateCtrl *, AL_TAllocator *, uint32_t algo, uint8_t fine_qp);
#endif
/* ---------------------------------------------------------------- hardware rate control */
/* DMA buffer "EP3", one block per core; "bUnk05" and so on of AL_THwRateCtrl have names here */
struct hwrc_rule { uint32_t bound; int8_t dqp[4]; };
struct hwrc_tables {
	struct hwrc_rule rule[16][4];	/* 0000 */
	uint32_t qp_scale[128];		/* 0200 */
	uint32_t reserved0[0x100];	/* 0400 */
	uint32_t reserved1[0x100];
	uint32_t reserved2[0x100];
	uint32_t reserved3[0x100];
	uint32_t status[8];		/* 1400 cleared */
};
RC_AT(struct hwrc_tables, qp_scale, 0x200); RC_AT(struct hwrc_tables, status, 0x1400); RC_SIZE(struct hwrc_tables, 0x1420);

struct hwrc_param {			/* [0] I, [1] P pictures */
	uint8_t reserved0[3];
	uint8_t enable;			/* 03 */
	uint8_t zero;			/* 04 */
	uint32_t unit_scale;		/* 08 */
	uint32_t clk_per_unit;		/* 0c */
	uint32_t bits_per_unit;		/* 10 */
	uint16_t unit_lcus;		/* 14 LCUs decided together */
	uint16_t units;			/* 16 of them in a row of this core */
	uint8_t min_qp, max_qp, first_qp, initial_qp;	/* 18 */
	uint8_t reserved1c, one;	/* 1c */
	uint32_t margin;		/* 20 bits_per_unit / 16 */
	uint16_t clk_slope, clk_offset;	/* 24 */
	uint32_t reserved28;
	uint32_t units_total;		/* 2c */
	uint32_t reserved30;
	uint8_t join_left, join_right, core;	/* 34 written by the scheduler */
	uint16_t lcu_width, lcu_height;	/* 38 */
};
RC_SIZE(struct hwrc_param, 0x3c); RC_AT(struct hwrc_param, lcu_width, 0x38);

int GetTargetSize(const AL_TRCParam *, const AL_TGopParam *, int type);
#if RC_T41
void PreprocessHwRateCtrl(const AL_TRCParam *, const AL_TGopParam *, uint8_t cores, int unused, int type, struct hwrc_tables *);
#else
void PreprocessHwRateCtrl(const AL_TRCParam *, const AL_TGopParam *, uint8_t cores, int type, struct hwrc_tables *);
#endif
void InitHwRateCtrl(struct hwrc_param hw[2], const AL_TRCParam *, const AL_TGopParam *, int width, int height,
		    uint8_t log2_lcu, int clk_per_lcu, int core_lcus);
void UpdateHwRateCtrlParam(struct hwrc_param hw[2], const AL_TRCParam *, const AL_TGopParam *);

/* ---------------------------------------------------------------- GOP manager */
/* references in the decoded picture buffer, sorted by falling POC distance as the DPB lists them */
struct avail_refs { int nr_short, nr_long; int poc[32], marking[32], pic_struct[32]; };
struct pic_ref { int pic_struct, marking, poc, reserved[2]; };
/* [0], [1] references of the slice, [2] unused, [3..5] other pictures to keep */
struct pic_refs { struct pic_ref ref[6]; };
struct poc_list { int n, poc[16]; };
struct ref_pic_set { struct poc_list before, keep, long_term; };	/* H.265 naming; "before" = used short-term */
RC_SIZE(struct ref_pic_set, 0xcc);

typedef struct AL_t_GopMngrCtx AL_TGopMngrCtx;
struct AL_t_GopMngrCtx {
	void (*SetStreamInfo)(AL_TGopMngrCtx *, int codec, int video_mode, uint16_t lcu_width, uint16_t lcu_height);
#if RC_T41
	void (*SetParam)(AL_TGopMngrCtx *, const AL_TGopParam *);
	int (*GetMaxRef)(AL_TGopMngrCtx *);
#else
	void (*SetParam)(AL_TGopMngrCtx *, const AL_TGopParam *, int codec);
	int (*GetMaxRef)(AL_TGopMngrCtx *, int codec);
#endif
	void (*NextPicture)(AL_TGopMngrCtx *, AL_TPictureInfo *);
	void (*MarkPicture)(AL_TGopMngrCtx *, AL_TPictureInfo *);
	void (*GetReferences)(AL_TGopMngrCtx *, AL_TPictureInfo *, const struct avail_refs *, struct pic_refs *, struct ref_pic_set *);
	void (*MakeRepeat)(AL_TGopMngrCtx *, AL_TPictureInfo *);	/* 18 */
	void (*Advance)(AL_TGopMngrCtx *, const AL_TPictureInfo *);
	void *reserved;							/* 20 */
#if RC_T41
	void (*UpdateStats)(AL_TGopMngrCtx *, const AL_TPictureInfo *, const AL_TEncSliceStatus *);
#else
	void (*UpdateStats)(AL_TGopMngrCtx *, int unused, const AL_TPictureInfo *, const AL_TEncSliceStatus *);
#endif
	void (*RestartGop)(AL_TGopMngrCtx *, unsigned int delay);	/* 28 */
	void (*SceneChange)(AL_TGopMngrCtx *, unsigned int delay);
	void (*MarkLongTerm)(AL_TGopMngrCtx *);
	void (*UseLongTerm)(AL_TGopMngrCtx *);
#if RC_T41
	void (*RestartGdr)(AL_TGopMngrCtx *);				/* 38, default manager only */
#endif
	void (*FlagPicture)(AL_TGopMngrCtx *);				/* 38, T41 3c */
	void (*Deinit)(AL_TGopMngrCtx *);
#if RC_T41
	AL_TAllocator *allocator;					/* 44 */
	void *handle, *mutex;
	void *reserved50, *reserved54;
	void *state;							/* 58 */
#else
	AL_TAllocator *allocator;					/* 40 */
	void *handle, *mutex;
#if RC_T40
	void *reserved4c;
#endif
	void *state;							/* 4c, T40 50 */
#endif
};
#if RC_T41
RC_AT(AL_TGopMngrCtx, allocator, 0x44); RC_SIZE(AL_TGopMngrCtx, 0x5c);

struct gop_config { uint32_t mode, codec; };
bool AL_GopMngr_Init(AL_TGopMngr *, AL_TAllocator *, const struct gop_config *);
#else
RC_AT(AL_TGopMngrCtx, allocator, 0x40); RC_SIZE(AL_TGopMngrCtx, RC_T40 ? 0x54 : 0x50);
#if RC_T40
bool AL_GopMngr_Init(AL_TGopMngr *, AL_TAllocator *, uint32_t gop_mode);
#else
bool AL_GopMngr_Init(AL_TGopMngr *, AL_TAllocator *, uint32_t gop_mode, uint8_t aom);
#endif
#endif

void AL_RateCtrl_ExtractStatistics(const AL_TEncSliceStatus *st, AL_RateCtrl_Statistics *out);

#endif
