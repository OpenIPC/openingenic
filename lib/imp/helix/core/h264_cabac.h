/* SPDX-License-Identifier: MIT */
#ifndef H264_CABAC_H
#define H264_CABAC_H

#include <stdint.h>

#define H264_NR_CTX 460		/* frame macroblocks, 4:2:0 */

extern const int8_t h264_ctx_mn[4][H264_NR_CTX][2];	/* I, then P with cabac_init_idc 0 to 2 */

#endif /* H264_CABAC_H */
