/* Rate control internals shared by the algorithms. SPDX-License-Identifier: MIT */
#ifndef RC_INT_H
#define RC_INT_H
#include <string.h>
#include "enc_rc_types.h"

#define HIDDEN __attribute__((visibility("hidden")))
#define TICKS 90000u			/* per second */

/* a * b / c without overflow in between; a zero divisor must not stop the process */
static inline uint32_t muldiv(uint32_t a, uint32_t b, uint32_t c)
{
	return c ? (uint64_t)a * b / c : 0;
}

static inline uint32_t percent(uint32_t part, uint32_t all)
{
	return all ? part * 100 / all : 0;
}

static inline int clamp(int x, int lo, int hi)
{
	return x < lo ? lo : x < hi ? x : hi;
}

/* for sums of bits over many pictures, which can pass 31 bits */
static inline int to_int(int64_t x)
{
	return x > INT32_MAX ? INT32_MAX : x < INT32_MIN ? INT32_MIN : (int)x;
}

/* bits that are sent in so many ticks; sizes are int in the calculations */
static inline uint32_t buffer_size(uint32_t ticks, uint32_t bitrate)
{
	return to_int((uint64_t)ticks * bitrate / TICKS);
}

static inline uint32_t at_least_1(uint32_t x)
{
	return x ? x : 1;
}

static inline uint32_t nr_blocks8(const AL_TEncSliceStatus *st)
{
	return st->uNumCU8x8 + st->uNumCU16x16 * 4 + st->uNumCU32x32 * 16 + st->uNumCU64x64 * 64;
}

static inline void *ctx_alloc(AL_TAllocator *a, size_t size, void **handle)
{
	*handle = AL_Allocator_Alloc(a, size);
	return *handle ? AL_Allocator_GetVirtualAddr(a, *handle) : NULL;
}

/* private state behind the first argument of a slot, see struct rc_calls */
static inline void *rc_state(AL_TRateCtrl_Self *self)
{
#if RC_T41
	return self;
#else
	return self->state;
#endif
}

#if RC_T41
#define RC_CALLS struct rc_calls calls;
#define RC_OFF(before, t41) (t41)
#else
#define RC_CALLS
#define RC_OFF(before, t41) (before)
#endif

/* T41 has QP limits for each picture type, those before one pair for all */
#define NR_QP_LIMITS (RC_T41 ? 3 : 1)
static inline int limit_index(int type)
{
	return NR_QP_LIMITS == 1 ? 0 : type <= AL_SLICE_I ? type : AL_SLICE_P;
}

/* ---- decoder buffer model, hrd.c ---- */
struct hrd {
	uint32_t size;			/* 00 bits */
	uint32_t delay;			/* 04 ticks from the first bit to the first removal */
	uint32_t clk, timescale;	/* 08 pictures/s = timescale / clk */
	uint32_t bitrate;		/* 10 */
	uint8_t cbr, allow_underflow;	/* 14 */
	uint32_t ready, ready_rem;	/* 18 last bit received, ticks + rem / bitrate */
	uint32_t removal, removal_rem;	/* 20 next picture leaves, ticks + rem / timescale */
	uint32_t seconds;		/* 28 taken off both times */
	uint32_t reserved;
	uint64_t total_bits;		/* 30 */
	uint32_t pictures;		/* 38 */
	uint32_t idle;			/* 3c ticks without transfer, VBR */
};
RC_SIZE(struct hrd, 0x40); RC_AT(struct hrd, total_bits, 0x30);

HIDDEN void hrd_init(struct hrd *, uint32_t size, uint32_t delay, uint32_t clk, uint32_t timescale, uint32_t bitrate,
		     bool cbr, bool allow_underflow);
HIDDEN void hrd_change(struct hrd *, uint32_t clk, uint32_t timescale, uint32_t bitrate);
HIDDEN int hrd_check(const struct hrd *, uint32_t bits);
HIDDEN void hrd_add(struct hrd *, uint32_t bits);
HIDDEN int hrd_level(const struct hrd *);
HIDDEN int hrd_margin(const struct hrd *);

/* ---- size as a function of QP, rc_model.c ---- */
#define STEP_ONE 10000u			/* scale of a step: size(qp) / size(qp + 1) */
#define RC_RATIO_ONE 1000		/* i_ratio, b_ratio, golden_ratio */
extern HIDDEN const uint32_t rc_qp_scale[103];
HIDDEN uint32_t scale_qp(uint32_t v, int steps, uint32_t step);
HIDDEN uint32_t predict_size(uint32_t bits, uint16_t from, uint16_t to, uint32_t step, int max_steps);
HIDDEN int find_qp(int bits, int16_t qp, int wanted, uint32_t step, int16_t min, int16_t max);
HIDDEN bool root_of_ratio(uint32_t ratio, int steps, uint32_t *step, int lo, int hi);
HIDDEN uint32_t learn_step(int bits0, uint16_t qp0, int bits1, uint16_t qp1, uint32_t step, int lo, int hi);

/* ---- CBR and VBR family, rc_adaptive.c ---- */
struct adaptive {			/* offsets of T31 and T40; T41 in brackets where a group starts */
	RC_CALLS
	uint8_t first;			/* 00 (28) SetParam not called yet */
	int timescale, clk;		/* 04 */
	int num_pel;			/* 0c */
	int max_quality, max_pel;	/* 10 capped modes */
#if RC_T41
	int quality[10];		/* (40) of the last picture by type, capped modes */
#endif
	int16_t min_qp[NR_QP_LIMITS];	/* 18 (68) */
	int16_t max_qp[NR_QP_LIMITS];
	int16_t initial_qp;		/* 1c (74) of P pictures */
	int16_t base_qp;		/* 1e the user's initial QP */
	int16_t qp;			/* 20 current level, QP of a P picture */
	int16_t max_change;		/* 22 per picture */
	int16_t prev_qp;		/* 24 */
	AL_TGopParam gop;		/* 28 (80) */
#if !RC_T41
	uint32_t pad44;
#endif
	struct hrd hrd;			/* 48 (a0) */
	int initial_level;		/* 88 (e0) */
	uint32_t target_bits;		/* 8c per picture */
	uint32_t gop_bits;		/* 90 per picture, corrected by the last I picture */
	uint32_t max_bits;		/* 94 per picture at the maximal rate */
#if RC_T41
	int max_skips, skips;		/* (f0) allowed in a row; now in a row */
#endif
	uint32_t pad98;
	uint32_t target_rate, max_rate;	/* 9c (fc) */
	int ip_delta, pb_delta, golden_delta;	/* a4 */
	uint32_t i_ratio, b_ratio, golden_ratio;	/* b0 (110) size against a P picture, 1/1000 */
	int carry;			/* bc debt or credit of the last I picture, spread over the P pictures */
#if RC_T41
	int last_class;			/* (120) as last_ref, but SLICE_GOLDEN if it was that */
#endif
	int last_ref, last_ref2;	/* c0 (124) types of the last two reference pictures */
	int bits[4];			/* c8 (12c) last size by type */
	int bits_qp[4];			/* d8 and its QP */
	int p_qp_sum;			/* e8 since the last I picture */
#if RC_T41
	int p_count;			/* (150) pictures in it */
#endif
	int p_wanted;			/* ec */
	int skip_pct;			/* f0 of the last picture */
	int last_bits;			/* f4 */
	uint32_t step[4];		/* f8 (160) learned step by type */
	int since_i;			/* 108 pictures, the I picture included */
	int mismatch[3];		/* 10c pictures in a row that looked like another type */
	uint8_t scn_chg_res;		/* 118 (180) */
	uint8_t qp_lowered;		/* 119 */
#if RC_T41
	uint8_t calm;			/* (182) no storm of intra blocks since the last limited change */
#endif
	int window, window_min, window_max, window_step;	/* 11c (184) low-delay GOP: pictures to look ahead */
#if RC_T41
	int codec;			/* (194) */
#else
	uint8_t fine_qp;		/* 12c QP scale 0-255 */
#endif
	uint8_t open_loop_i;		/* 12d (198) */
	uint8_t auto_ip;		/* 12e */
	uint8_t limit_credit;		/* 12f VBR: do not lower the QP while the past was too cheap */
	int unit;			/* 130 (19c) smallest QP change */
	int step_max, step_max_b, step_min;	/* 134 */
	uint8_t golden, golden_freq;	/* 140 (1ac) */
	uint8_t delayed;		/* 142 */
	uint8_t sc_prevention;		/* 143 */
#if RC_T41
	uint8_t limit_skips;		/* (1b0) configured; not used, see check_compliance() */
#endif
	uint32_t pad144;
};
RC_AT(struct adaptive, first, RC_OFF(0, 0x28)); RC_AT(struct adaptive, gop, RC_OFF(0x28, 0x80));
RC_AT(struct adaptive, hrd, RC_OFF(0x48, 0xa0)); RC_AT(struct adaptive, initial_level, RC_OFF(0x88, 0xe0));
RC_AT(struct adaptive, i_ratio, RC_OFF(0xb0, 0x110)); RC_AT(struct adaptive, bits, RC_OFF(0xc8, 0x12c));
RC_AT(struct adaptive, step, RC_OFF(0xf8, 0x160)); RC_AT(struct adaptive, since_i, RC_OFF(0x108, 0x170));
RC_AT(struct adaptive, scn_chg_res, RC_OFF(0x118, 0x180)); RC_AT(struct adaptive, unit, RC_OFF(0x130, 0x19c));
RC_AT(struct adaptive, golden, RC_OFF(0x140, 0x1ac)); RC_SIZE(struct adaptive, RC_OFF(0x148, 0x1b8));

/* T41 has no fine QP scale any more */
static inline bool is_fine(const struct adaptive *s)
{
#if RC_T41
	return false;
#else
	return s->fine_qp;
#endif
}

/* limits of a type or of SLICE_GOLDEN */
static inline int clip_qp(const struct adaptive *s, int qp, int type)
{
	return clamp(qp, s->min_qp[limit_index(type)], s->max_qp[limit_index(type)]);
}

/* numbers of one encoded picture */
struct pic_result { int bits; int skip_pct, intra_pct, residual_pct; bool still; };

/* what the caller of AL_RateCtrl_Init() chooses besides the algorithm */
struct rc_kind { uint8_t fine_qp; int codec; bool limit_skips, limit_credit; };

void AL_RateCtrl_Deinit(AL_TRateCtrl *);
void AL_GopMngr_Deinit(AL_TGopMngr *);

HIDDEN struct rc_calls *rc_new(AL_TRateCtrl_Ctx *, size_t size);
HIDDEN struct rc_calls *adaptive_init(AL_TRateCtrl_Ctx *, const struct rc_kind *);
HIDDEN void adaptive_set_param(AL_TRateCtrl_Self *, const AL_TRCParam *, const AL_TGopParam *);
HIDDEN void adaptive_measure(struct pic_result *, const AL_TEncSliceStatus *, int bits);
HIDDEN void adaptive_auto_ip(struct adaptive *, int intra_pct);
HIDDEN void adaptive_account(struct adaptive *, const AL_TPictureInfo *, struct pic_result *, int filler_bits);
HIDDEN int adaptive_after_skip(const struct adaptive *, bool still);
HIDDEN int adaptive_wanted(struct adaptive *, const AL_TPictureInfo *, const struct pic_result *, bool correct_i, int pictures,
			   int *i_size);
HIDDEN int adaptive_search(const struct adaptive *, const AL_TPictureInfo *, int bits, int wanted, int dir);
HIDDEN int adaptive_look_ahead(struct adaptive *);
struct sizes { int b, p, golden; };
HIDDEN void adaptive_predict(const struct adaptive *, int dqp, int cap, struct sizes *);
HIDDEN int64_t adaptive_drain(const struct adaptive *, const struct sizes *, int pictures);
HIDDEN int adaptive_still(const struct adaptive *, int dqp);
/* the original's product has 32 bits: far below zero it became a large level */
static inline int three_quarters(int level) { return (int64_t)level * 3 / 4; }
HIDDEN void adaptive_catch_peak(struct adaptive *, int bits, int level);
#if RC_T41
HIDDEN int adaptive_check(struct adaptive *, int bits, bool limit_skips);
#endif

HIDDEN bool cbr_init(AL_TRateCtrl_Ctx *, const struct rc_kind *);
HIDDEN bool vbr_init(AL_TRateCtrl_Ctx *, const struct rc_kind *);
HIDDEN bool capped_init(AL_TRateCtrl_Ctx *, const struct rc_kind *);
HIDDEN bool jpeg_init(AL_TRateCtrl_Ctx *);
enum fixed_kind { FIXED_CONST = 1, FIXED_RAMP = 2, FIXED_FILLER = 3 };
HIDDEN bool fixed_init(AL_TRateCtrl_Ctx *, enum fixed_kind);
HIDDEN bool low_latency_init(AL_TRateCtrl_Ctx *);
HIDDEN bool bypass_init(AL_TRateCtrl_Ctx *);
#endif
