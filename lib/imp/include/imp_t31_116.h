/*
 * Functions of libimp 1.1.6 the 1.1.5 headers do not have.  Prototypes read from the code.
 * SPDX-License-Identifier: MIT
 */
#ifndef IMP_T31_116_H
#define IMP_T31_116_H
#include <stddef.h>
#include "imp_t31.h"
/* rotate: 0 off, 1 left, 2 right (stored as a byte in the channel, +0x2ed); size of the picture before rotation */
int IMP_FrameSource_SetChnRotate(int chn, uint8_t rotate, int width, int height);
/* bytes of physical memory for OSD pictures; must come before IMP_System_Init(), which allocates it */
int IMP_OSD_SetPoolSize(int bytes);
/* IMP_FrameSource_{Create,Set}ChnAttr copy 0x50 bytes; the 1.1.5 header's structure has only 0x3c */
typedef struct {
	IMPFSChnAttr a;
	struct { int enable, left, top, width, height; } fcrop;	/* crop of the frame after scaling */
} IMPFSChnAttr116;
_Static_assert(sizeof(IMPFSChnAttr116) == 0x50, "IMPFSChnAttr116");
/* IMPFrameInfo grew from 40 to 48 bytes between 1.1.5 and 1.1.6; what contains it moved */
typedef struct {
	int index, pool_idx;
	uint32_t width, height, pixfmt, size, phyAddr, virAddr;
	int64_t timeStamp;		/* 20 us since IMP_System_Init() */
	uint32_t rotated;		/* 28 1: IMP_FrameSource_SetChnRotate() turned this picture */
	uint32_t r2c;
} IMPFrameInfo116;
_Static_assert(sizeof(IMPFrameInfo116) == 48, "IMPFrameInfo116");
typedef struct {
	int sense[52];			/* 000 */
	int skipFrameCnt;		/* 0d0 */
	IMPFrameInfo116 frameInfo;	/* 0d8 only width and height are read */
	IMPRect roiRect[52];		/* 108 */
	int roiRectCnt;			/* 448 */
} IMP_IVS_MoveParam116;
_Static_assert(offsetof(IMP_IVS_MoveParam116, roiRectCnt) == 0x448 && sizeof(IMP_IVS_MoveParam116) == 0x450, "IMP_IVS_MoveParam116");
#endif
