/* SPDX-License-Identifier: MIT
 * Shared by osd.c, osd_mem.c, ipu.c, dbox.c and isp_osd.c. */
#ifndef OSD_INT_H
#define OSD_INT_H
#include "osd_chip.h"

#define HIDDEN __attribute__((visibility("hidden")))

/* ---- osd_mem.c: pictures of OSD_REG_PIC_RMEM in the pool ---- */
struct osd_mem_node {
	struct osd_mem_node *next;
	uint32_t addr, size;
	uint32_t old;			/* address the region still has, until follow_moves() in osd.c */
	int busy;
};
struct osd_mem {
	uint32_t base, size;
	struct osd_mem_node *first;	/* by address, without gaps */
};
HIDDEN void osd_mem_init(struct osd_mem *, uint32_t base, uint32_t size);
HIDDEN void osd_mem_exit(struct osd_mem *);
/* 0: no room.  May move the other pictures; their nodes then have addr != old. */
HIDDEN uint32_t osd_mem_alloc(struct osd_mem *, size_t size);
HIDDEN int osd_mem_free(struct osd_mem *, uint32_t addr);
HIDDEN uint32_t osd_mem_used(const struct osd_mem *);	/* bytes up to the end of the last picture */
HIDDEN uint32_t osd_mem_busy(const struct osd_mem *);	/* the same without the gaps */
HIDDEN void osd_mem_compact(struct osd_mem *);		/* moves pictures as osd_mem_alloc() does */

/* ---- ipu.c: the 2D unit ---- */
/* pixel formats of the unit and its driver */
enum {
	IPU_RGBA8888 = 1, IPU_RGBX8888 = 2, IPU_BGRA8888 = 5, IPU_RGBA5551 = 6, IPU_ABGR8888 = 8, IPU_ARGB8888 = 9,
	IPU_YUV422SP = 0x10, IPU_YUV420I = 0x15, IPU_NV12 = 0x18, IPU_NV21 = 0x19, IPU_BGRA5551 = 0x1a, IPU_HSV = 0x1b,
	IPU_YUV420B = 0x24, IPU_BGRX8888 = 0x1ff, IPU_JZ_YUV420P = 0x47700001, IPU_JZ_YUV420B = 0x47700002,
};
enum { IPU_CMD_CSC = 0x10, IPU_NR_OSD = 4 };	/* bits 0-3: picture n is used */
#define IPU_PIXEL_ALPHA 0x100			/* in ipu_layer.alpha: the picture's alpha, not the global one */

struct ipu_layer {
	uint32_t fmt, alpha;
	uint32_t x, y, w, h;
	uint32_t vaddr;		/* 0: no picture, fill with ayuv */
	uint32_t paddr;		/* 0: copy the picture to the pool first */
	uint32_t ayuv;
};
struct ipu_osd {
	uint32_t cmd;
	uint32_t w, h, fmt, paddr, vaddr;	/* the picture drawn on */
	struct ipu_layer layer[IPU_NR_OSD];
};
extern HIDDEN struct imp_alloc osd_pool;	/* of osd.c */
/* used: bytes at the start of the pool that hold pictures of regions.
 * -1: error; a picture that cannot be drawn is left out, the others are drawn all the same. */
HIDDEN int ipu_draw(const struct ipu_osd *, uint32_t used);
/* how many pictures ipu_draw() will find no room for */
HIDDEN int ipu_no_room(const struct ipu_osd *, uint32_t used);
HIDDEN void ipu_close(void);

/* ---- dbox.c: the unit for lines and rectangles ---- */
enum { DBOX_RECT, DBOX_CORNERS, DBOX_HORIZONTAL, DBOX_VERTICAL };
struct dbox_box {
	uint32_t x, y, w, h;
	uint32_t line_width, corner_length;	/* of DBOX_CORNERS */
	uint32_t type, argb;
};
struct dbox_param {			/* the driver's */
	uint32_t paddr, w, h;		/* the picture drawn on */
	uint32_t nr, r10;
	struct dbox_box box[24];
};
SIZE(struct dbox_param, 0x314);
HIDDEN int dbox_draw(const struct dbox_param *);

/* ---- isp_osd.c: pictures drawn by the ISP ---- */
HIDDEN int isp_osd_init(void);
HIDDEN void isp_osd_exit(void);
#endif
