/* SPDX-License-Identifier: MIT */
/* Which memory pool an encoder channel takes its buffers from. */
#include "base.h"
#include "chip.h"

#if HAVE_MEMPOOL
#define TAG "MemPool"
#if defined CHIP_T23 || defined CHIP_T41
#define HARMLESS ", If you don't use MemPool, don't pay attention!!"
#else
#define HARMLESS ""
#endif

/* pool + 1, so that 0 means none.  The original has room for 32 channels, but checks for 33. */
static int pool_of[32];
enum { NR_CHN = sizeof pool_of / sizeof *pool_of };

int IMP_Encoder_ClearPoolId(void)
{
	for (int i = 0; i < NR_CHN; i++) pool_of[i] = 0;
	return 0;
}

int IMP_Encoder_SetPool(int chn, int pool)
{
	if (chn < 0 || chn >= NR_CHN) {
		LOGE(TAG, "%s(%d):chnNum(%d) error\n", __func__, __LINE__, chn);
		return -1;
	}
	if (!IMP_MemPool_GetById(pool)) {
		LOGE(TAG, "%s(%d):POOL is not init\n", __func__, __LINE__);
		return -1;
	}
	if (pool_of[chn]) {
		LOGE(TAG, "%s(%d):pools already set\n", __func__, __LINE__);
		return -1;
	}
	pool_of[chn] = pool + 1;
	return 0;
}

int IMP_Encoder_GetPool(int chn)
{
	if (chn < 0 || chn >= NR_CHN) {
		LOGE(TAG, "%s(%d):chnNum(%d) error\n", __func__, __LINE__, chn);
		return -1;
	}
	if (!pool_of[chn]) LOGE(TAG, "%s(%d):chnNum: %d not bind pool" HARMLESS "\n", __func__, __LINE__, chn);
	return pool_of[chn] - 1;
}
#endif
