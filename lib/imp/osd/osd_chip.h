/* SPDX-License-Identifier: MIT
 * What differs between the chips.  Build with -DCHIP_T41, _T40, _T31, _T30, _T23, _T21, _T20 or _T10.
 * The API of T30 and older is that of T31's headers without what came later.  T10 and T20 have the same
 * library, which asks get_cpu_id(); so does this one, whichever of the two it is built for. */
#ifndef OSD_CHIP_H
#define OSD_CHIP_H

#if defined CHIP_T31
#define HAVE_POOL_PICTURES 1	/* OSD_REG_PIC_RMEM */
#define HAVE_PARTIAL 1		/* frames that the ISP still writes */
#define HAVE_ROTATED 1		/* vbm_frame.rotated */
#define NV12_GLOBAL_ALPHA 1	/* else drawn as if it had alpha of its own */
#define PLACE_WITH_OFFSET 0	/* the 2D unit draws at offPos, cut to the frame */
#define OSD_POOL_SIZE 0x100000
#elif defined CHIP_T23
#define NEW_API 1		/* error codes, new numbers of the region types, drawing by the ISP */
#define HAVE_POOL_PICTURES 1
#define PLACE_WITH_OFFSET 0
#define NV12_GLOBAL_ALPHA 1
#define OSD_POOL_SIZE 1		/* the application has to set it */
#elif defined CHIP_T21 || defined CHIP_T30 || defined CHIP_T20 || defined CHIP_T10
#define OLD_API 1
#define HAVE_POOL_PICTURES 0
#define NV12_GLOBAL_ALPHA 0
#define PLACE_WITH_OFFSET 1
#define OSD_POOL_SIZE 0x100000
#ifndef CHIP_T21
#define HAVE_SIZE_CHECK 0
#endif
#if defined CHIP_T20 || defined CHIP_T10
#define MAY_BE_T10 1
#endif
#elif defined CHIP_T41
#define NEW_API 1
#define HAVE_POOL_PICTURES 1
#define HAVE_PARTIAL 1
#define HAVE_DBOX 1		/* /dev/dbox draws lines and rectangles */
#define PLACE_WITH_OFFSET 0
#define NV12_GLOBAL_ALPHA 1
#define OSD_POOL_SIZE 1
#elif defined CHIP_T40
#define NEW_API 1
#define HAVE_ERROR_CODES 0
#define HAVE_POOL_PICTURES 1
#define HAVE_PARTIAL 1
#define HAVE_DBOX 1
#define PLACE_WITH_OFFSET 0
#define NV12_GLOBAL_ALPHA 1
#define OSD_POOL_SIZE 0x100000
#define ISP_POOL_SIZE 0x80
#else
#error "no CHIP_xxx given"
#endif

#ifndef NEW_API
#define NEW_API 0
#endif
#ifndef OLD_API
#define OLD_API 0
#endif
#ifndef MAY_BE_T10
#define MAY_BE_T10 0		/* T10's 2D unit draws nothing but BGRA and ignores the global alpha */
#endif
#ifndef HAVE_SIZE_CHECK
#define HAVE_SIZE_CHECK 1		/* nothing is drawn of a region without width or height */
#endif
#ifndef BEYOND_EDGE
#define BEYOND_EDGE 0		/* 1, only for comparisons: as the original on T10 and T20, one pixel too far */
#endif
#ifndef HAVE_ERROR_CODES
#define HAVE_ERROR_CODES NEW_API
#endif
#ifndef HAVE_DBOX
#define HAVE_DBOX 0
#endif
#ifndef ISP_POOL_SIZE
#define ISP_POOL_SIZE 1		/* the application has to set it */
#endif
#ifndef HAVE_PARTIAL
#define HAVE_PARTIAL 0
#endif
#ifndef HAVE_ROTATED
#define HAVE_ROTATED 0
#endif

#ifdef CHIP_T31
#include "imp_int.h"
#else
#if NEW_API
#include "osd_api.h"
#else
#include "imp_t31.h"
#endif
#include "osd_core.h"
#endif

#define LOGV(tag, ...) imp_log_fun(2, IMP_Log_Get_Option(), 2, tag, __FILE__, __LINE__, __func__, __VA_ARGS__)

#if HAVE_ERROR_CODES
enum {
	ERR_CHN = IMP_ERR_OSD_CHNID, ERR_PARAM = IMP_ERR_OSD_PARAM, ERR_UNEXIST = IMP_ERR_OSD_UNEXIST, ERR_NULL = IMP_ERR_OSD_NULL_PTR,
	ERR_CONFIG = IMP_ERR_OSD_NOT_CONFIG, ERR_SUPPORT = IMP_ERR_OSD_NOT_SUPPORT, ERR_NOMEM = IMP_ERR_OSD_NOMEM,
	ERR_CREATE = IMP_ERR_OSD_RESOURCE_REQUEST,
};
#else
enum { ERR_CHN = -1, ERR_PARAM = -1, ERR_UNEXIST = -1, ERR_NULL = -1, ERR_CONFIG = -1, ERR_SUPPORT = -1, ERR_NOMEM = -1, ERR_CREATE = -1 };
#endif

static inline int is_line(int type)
{
#if NEW_API
	return type == OSD_REG_HORIZONTAL_LINE || type == OSD_REG_VERTICAL_LINE || type == OSD_REG_SLASH;
#else
	return type == OSD_REG_LINE;
#endif
}
static inline int in_pool(int type) { return HAVE_POOL_PICTURES && type == OSD_REG_PIC_RMEM; }
static inline int is_picture(int type) { return type == OSD_REG_PIC || in_pool(type); }
static inline int on_heap(int type) { return type == OSD_REG_BITMAP || type == OSD_REG_PIC; }
static inline int has_data(int type) { return on_heap(type) || in_pool(type); }
/* drawn by the hardware behind /dev/dbox */
static inline int by_dbox(int type)
{
#if HAVE_DBOX
	return type == OSD_REG_HORIZONTAL_LINE || type == OSD_REG_VERTICAL_LINE || type == OSD_REG_RECT || type == OSD_REG_FOUR_CORNER_RECT;
#else
	return 0;
#endif
}
/* regions IMP_OSD_SetRgnAttrWithTimestamp() takes */
static inline int can_be_timed(int type) { return (!NEW_API && is_line(type)) || type == OSD_REG_RECT || type == OSD_REG_COVER; }
#endif
