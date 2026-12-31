/*
 * Rate control: choice of the algorithm.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

/*
 * Private state and call table: on T41 the table is part of the state, before that of the context. Slots
 * that an algorithm does not have are NULL (the original leaves some of them undefined).
 */
struct rc_calls *rc_new(AL_TRateCtrl_Ctx *ctx, size_t size)
{
	struct rc_calls *c;

	ctx->state = ctx_alloc(ctx->allocator, size, &ctx->handle);
	if (!ctx->state)
		return NULL;
	c = rc_call(ctx);
	memset(c, 0, sizeof *c);
	return c;
}

#if !RC_T31
bool AL_RateCtrl_Init(AL_TRateCtrl *rc, AL_TAllocator *allocator, uint32_t algo, const struct rc_config *cfg)
#else
bool AL_RateCtrl_Init(AL_TRateCtrl *rc, AL_TAllocator *allocator, uint32_t algo, uint8_t fine_qp)
#endif
{
	AL_TRateCtrl_Ctx *ctx = (void *)rc;
	struct rc_kind kind = { .limit_credit = algo != RC_ALGO_CAPPED_QUALITY };
	bool ok;

	/* the original leaves some of these open if it fails, and the caller's cleanup then uses them */
	memset(ctx, 0, sizeof *ctx);
	ctx->allocator = allocator;

	/* the scheduler has no configuration for the algorithms without a model */
#if RC_T41
	if (cfg) {
		kind.codec = cfg->codec;
		kind.limit_skips = algo == RC_ALGO_CBR && cfg->limit_skips;
	}
#elif RC_T40
	if (cfg)
		kind.fine_qp = cfg->fine_qp;
#else
	kind.fine_qp = fine_qp;
#endif

	switch (algo) {
	case RC_ALGO_CBR:
#if RC_T41
		if (kind.codec == 4) {
			ok = jpeg_init(ctx);
			break;
		}
#endif
		ok = cbr_init(ctx, &kind);
		break;
	case RC_ALGO_VBR: ok = vbr_init(ctx, &kind); break;
	case RC_ALGO_CONST_QP: ok = fixed_init(ctx, FIXED_CONST); break;
#if RC_T31
	case RC_ALGO_TEST_RAMP: ok = fixed_init(ctx, FIXED_RAMP); break;
	case RC_ALGO_TEST_FILLER: ok = fixed_init(ctx, FIXED_FILLER); break;
#endif
	case RC_ALGO_LOW_LATENCY: ok = low_latency_init(ctx); break;
	case RC_ALGO_BYPASS: ok = bypass_init(ctx); break;
	case RC_ALGO_CAPPED_VBR:
	case RC_ALGO_CAPPED_QUALITY: ok = capped_init(ctx, &kind); break;
	default: return false;
	}
	if (!ok)
		return false;

	ctx->mutex = Rtos_CreateMutex();
	if (!ctx->mutex) {
		AL_RateCtrl_Deinit(rc);
		return false;
	}
	return true;
}

/* Allowed after a failed init, too. */
void AL_RateCtrl_Deinit(AL_TRateCtrl *rc)
{
	AL_TRateCtrl_Ctx *ctx = (void *)rc;

	if (ctx->handle) {
		if (rc_call(ctx)->Deinit)
			rc_call(ctx)->Deinit(rc_self(ctx));
		AL_Allocator_Free(ctx->allocator, ctx->handle);
	}
	if (ctx->mutex)
		Rtos_DeleteMutex(ctx->mutex);
	ctx->mutex = NULL;
	ctx->handle = NULL;
}

/* What the application gets of a picture's status. */
void AL_RateCtrl_ExtractStatistics(const AL_TEncSliceStatus *st, AL_RateCtrl_Statistics *out)
{
	out->uNumLCUs = st->uNumLCUs;
	out->uNumBytes = st->uNumBytes;
	out->uNumBins = st->uNumBins;
	out->uNumIntra = st->uNumIntra;
	out->uNumSkip = st->uNumSkip;
	out->uNumCU8x8 = st->uNumCU8x8;
	out->uNumCU16x16 = st->uNumCU16x16;
	out->uNumCU32x32 = st->uNumCU32x32;
	out->uSumQP = st->iSumQP;
	out->uMinQP = st->iMinQP;
	out->uMaxQP = st->iMaxQP;
}
