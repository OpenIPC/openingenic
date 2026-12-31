/* SPDX-License-Identifier: MIT
 * The parts of the public headers imp_common.h, imp_ivs.h, imp_ivs_move.h,
 * imp_ivs_base_move.h and imp_log.h that motion detection needs, with the
 * layout of each chip's library. */
#ifndef IVS_H
#define IVS_H
#include <stdint.h>

typedef struct {
	int index, pool_idx;
	uint32_t width, height, pixfmt, size;
	uint32_t phyAddr, virAddr;
#if defined(T23) || defined(T40) || defined(T41)
	uint32_t direct_phyAddr;	/* T40: pool */
	void *pool;
#endif
	int64_t timeStamp;
#ifdef T31
	uint32_t reserved[2];
#endif
} IMPFrameInfo;

typedef struct { int x, y; } IMPPoint;
typedef struct { IMPPoint p0, p1; } IMPRect;

#define PIX_FMT_NV12 10

typedef struct IMPIVSInterface IMPIVSInterface;
struct IMPIVSInterface {
	void *param;
	int paramSize;
	int pixfmt;
	int (*init)(IMPIVSInterface *);
	void (*exit)(IMPIVSInterface *);
	int (*preProcessSync)(IMPIVSInterface *, IMPFrameInfo *);
	int (*processAsync)(IMPIVSInterface *, IMPFrameInfo *);
	int (*getResult)(IMPIVSInterface *, void **);
	int (*releaseResult)(IMPIVSInterface *, void *);
	int (*getParam)(IMPIVSInterface *, void *);
	int (*setParam)(IMPIVSInterface *, void *);
	int (*flushFrame)(IMPIVSInterface *);
	void *priv;
};

#define IMP_IVS_MOVE_MAX_ROI_CNT 52

typedef struct {
	int sense[IMP_IVS_MOVE_MAX_ROI_CNT];
	int skipFrameCnt;
	IMPFrameInfo frameInfo;
	IMPRect roiRect[IMP_IVS_MOVE_MAX_ROI_CNT];
	int roiRectCnt;
} IMP_IVS_MoveParam;

typedef struct { int retRoi[IMP_IVS_MOVE_MAX_ROI_CNT]; } IMP_IVS_MoveOutput;

typedef struct {
	int skipFrameCnt, referenceNum, sadMode, sense;
	IMPFrameInfo frameInfo;
} IMP_IVS_BaseMoveParam;

typedef struct {
	int ret;
	uint8_t *data;
	int datalen;
#if !defined(T10) && !defined(T20)
	int64_t timeStamp;	/* of the frame; not in the older headers */
#endif
} IMP_IVS_BaseMoveOutput;

IMPIVSInterface *IMP_IVS_CreateMoveInterface(IMP_IVS_MoveParam *);
void IMP_IVS_DestroyMoveInterface(IMPIVSInterface *);
IMPIVSInterface *IMP_IVS_CreateBaseMoveInterface(IMP_IVS_BaseMoveParam *);
void IMP_IVS_DestroyBaseMoveInterface(IMPIVSInterface *);
int IMP_IVS_ReleaseData(void *vaddr);

void imp_log_fun(int level, int option, int out, const char *tag, const char *file,
	int line, const char *func, const char *fmt, ...);
int IMP_Log_Get_Option(void);
#define LOG(level, tag, ...) imp_log_fun(level, IMP_Log_Get_Option(), 2, tag, \
	__FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_DEBUG 3
#define LOG_ERROR 6

#endif
