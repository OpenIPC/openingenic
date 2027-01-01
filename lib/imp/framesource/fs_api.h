/* SPDX-License-Identifier: MIT
 * Frame source functions that include/imp_t31.h does not declare. */
#ifndef FS_API_H
#define FS_API_H
#if defined CHIP_T31 || defined CHIP_T23 || defined CHIP_T21
#include "imp_int.h"
#else
#include "../base/core.h"
enum { FS_NONE, FS_CREATED, FS_ENABLED };	/* state of a channel */
#endif
struct undistort;
int IMP_FrameSource_GetChnAttr(int chn, IMPFSChnAttr *attr);
int IMP_FrameSource_SetSource(int extchn, int source);
int IMP_FrameSource_GetFrameDepth(int chn, int *depth);
int IMP_FrameSource_SetFrameDepthCopyType(int chn, int nocopy);
int IMP_FrameSource_GetTimedFrame(int chn, IMPFrameTimestamp *framets, int block, void *data, IMPFrameInfo *info);
int IMP_FrameSource_SnapFrame(int chn, IMPPixelFormat fmt, int width, int height, void *data, IMPFrameInfo *info);
int IMP_FrameSource_SetMaxDelay(int chn, int max);	/* T23: with more than 4 no picture comes */
int IMP_FrameSource_GetMaxDelay(int chn, int *max);
int IMP_FrameSource_SetDelay(int chn, int cnt);
int IMP_FrameSource_GetDelay(int chn, int *cnt);
int IMP_FrameSource_SetChnFifoAttr(int chn, IMPFSChnFifoAttr *attr);
int IMP_FrameSource_GetChnFifoAttr(int chn, IMPFSChnFifoAttr *attr);
int IMP_FrameSource_ChnStatQuery(int chn, IMPFSChannelState *state);
int IMP_FrameSource_SetFrameOffset(int chn, int x, int y);
int IMP_FrameSource_EnableChnUndistort(int chn, struct undistort *u);
int IMP_FrameSource_DisableChnUndistort(int chn);
int IMP_FrameSource_CloseNCUInfo(void);
int IMP_FrameSource_SetPool(int chn, int pool);
int IMP_FrameSource_GetPool(int chn);
int IMP_FrameSource_ClearPoolId(void);
/* for the ISP API and sys_funcs[] */
int FrameSourceInit(void);
int FrameSourceExit(void);
int set_framesource_fps(int num, int den);
int set_framesource_changewait_cnt(void);
/* T23, T21 */
int set_sensor_resolution(int width, int height);
int get_sensor_resolution(int *width, int *height);
/* T40, T41 */
typedef struct { int i2d_enable, flip_enable, mirr_enable, rotate_enable, rotate_angle; } IMPFSI2DAttr;
int IMP_FrameSource_SetI2dAttr(int chn, IMPFSI2DAttr *attr);
int IMP_FrameSource_GetI2dAttr(int chn, IMPFSI2DAttr *attr);
int IMP_FrameSource_GetFrameEx(int chn, IMPFrameInfo **frame);
int IMP_FrameSource_ReleaseFrameEx(int chn, IMPFrameInfo *frame);
/* T41 */
typedef struct { int enable, width, height; } IMPFrameAlign;	/* 0, 1, 2: 8, 16, 32 */
int IMP_FrameSource_SetYuvAlign(int chn, IMPFrameAlign *align);
int IMP_FrameSource_ExternInject_CreateChn(int chn, IMPFSChnAttr *attr);
int IMP_FrameSource_ExternInject_DestroyChn(int chn);
int IMP_FrameSource_ExternInject_EnableChn(int chn);
int IMP_FrameSource_ExternInject_DisableChn(int chn);
int IMP_FrameSource_DequeueBuffer(int chn, IMPFrameInfo **frame);
int IMP_FrameSource_QueueBuffer(int chn, IMPFrameInfo *frame);
/* T23 */
int IMP_FrameSource_SetDirectModeAttr(int chn, int data_threshold);
int IMP_FrameSource_GetDirectModeAttr(int chn, int *data_threshold);
#endif
