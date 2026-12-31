/* SPDX-License-Identifier: MIT
 * The public types of the OSD and IVS of T23, T40 and T41 and the ISP functions behind them, written
 * from the SDKs' interface; the layouts were compared with the SDKs' headers.  T21 and T31:
 * imp_t31.h. */
#ifndef OSD_API_H
#define OSD_API_H
#include <stdint.h>

typedef enum { DEV_ID_FS, DEV_ID_ENC, DEV_ID_DEC, DEV_ID_IVS, DEV_ID_OSD, DEV_ID_FG1DIRECT, DEV_ID_RESERVED_END = 23 } IMPDeviceID;
typedef struct { IMPDeviceID deviceID; int groupID, outputID; } IMPCell;
typedef struct { int x, y; } IMPPoint;
typedef struct { IMPPoint p0, p1; } IMPRect;
typedef struct { IMPPoint p0; } IMPLine;
typedef struct {
	int index, pool_idx;
	uint32_t width, height, pixfmt, size, phyAddr, virAddr;
#ifndef CHIP_T40
	uint32_t direct_phyAddr;
#endif
#ifndef CHIP_T23
	void *pool;
#endif
	int64_t timeStamp;
} IMPFrameInfo;
typedef enum {		/* those the OSD knows */
	PIX_FMT_YUV420P = 0, PIX_FMT_MONOWHITE = 8, PIX_FMT_NV12 = 10, PIX_FMT_NV21 = 11,
	PIX_FMT_ARGB = 14, PIX_FMT_RGBA, PIX_FMT_ABGR, PIX_FMT_BGRA, PIX_FMT_RGB565LE = 19,
	PIX_FMT_RGB555LE = 21, PIX_FMT_BGR555LE = 25, PIX_FMT_HSV = 35, PIX_FMT_NB,
} IMPPixelFormat;

/* ---- what the ISP can draw ---- */
typedef enum { IMPISP_TUNING_OPS_MODE_DISABLE, IMPISP_TUNING_OPS_MODE_ENABLE, IMPISP_TUNING_OPS_MODE_BUTT } IMPISPTuningOpsMode;
typedef enum { IMPISP_MASK_TYPE_RGB, IMPISP_MASK_TYPE_YUV } IMPISP_MASK_TYPE;
typedef enum { IMP_ISP_PIC_ARGB_8888, IMP_ISP_PIC_ARGB_1555, IMP_ISP_PIC_ARGB_1100 /* T23 */ } IMPISPPICTYPE;
#ifdef CHIP_T41
typedef enum { IMP_ISP_ARGB_TYPE_ARGB, IMP_ISP_ARGB_TYPE_BGRA = 13 } IMPISPARGBType;
#else
typedef enum { IMP_ISP_ARGB_TYPE_BGRA, IMP_ISP_ARGB_TYPE_ARGB = 13 } IMPISPARGBType;
#endif
#ifdef CHIP_T23
typedef enum { IMP_ISP_DRAW_WIND, IMP_ISP_DRAW_RANGE, IMP_ISP_DRAW_LINE } IMPISPDrawType;
#else
typedef enum { IMP_ISP_DRAW_LINE, IMP_ISP_DRAW_RANGE, IMP_ISP_DRAW_WIND } IMPISPDrawType;
#endif
#ifdef CHIP_T40
#define F(name, prefix) prefix##name	/* the same members with longer names */
#else
#define F(name, prefix) name
#endif
typedef struct color_value {
	struct { unsigned char r_value, g_value, b_value; } F(argb, mask_);
	struct { unsigned char y_value, u_value, v_value; } F(ayuv, mask_);
} IMP_ISP_COLOR_VALUE;
typedef struct {
	uint8_t F(enable, wind_);
	uint16_t F(left, wind_), F(top, wind_), F(width, wind_), F(height, wind_);
	IMP_ISP_COLOR_VALUE F(color, wind_);
	uint8_t F(line_width, wind_), F(alpha, wind_);
} IMPISPDrawWindAttr;
typedef struct {
	uint8_t F(enable, rang_);
	uint16_t F(left, rang_), F(top, rang_), F(width, rang_), F(height, rang_);
	IMP_ISP_COLOR_VALUE F(color, rang_);
	uint8_t F(line_width, rang_), F(alpha, rang_);
	uint16_t F(extend, rang_);
} IMPISPDrawRangAttr;
typedef struct {
	uint8_t F(enable, line_);
	uint16_t F(startx, line_), F(starty, line_), F(endx, line_), F(endy, line_);
	IMP_ISP_COLOR_VALUE F(color, line_);
	uint8_t F(width, line_), F(alpha, line_);
} IMPISPDrawLineAttr;
#undef F

#ifdef CHIP_T40		/* everything of a sensor in one structure */
typedef struct {
	IMPISPDrawType type;
	IMPISP_MASK_TYPE color_type;
	union { IMPISPDrawWindAttr wind; IMPISPDrawRangAttr rang; IMPISPDrawLineAttr line; } draw_cfg;
} IMPISPDrawUnitAttr;
typedef struct { IMPISPDrawUnitAttr draw_chx[2][16]; } IMPISPDrawAttr;
typedef struct isp_mask_block_par {
	unsigned char mask_en;
	unsigned short mask_pos_top, mask_pos_left, mask_width, mask_height;
	IMPISP_MASK_TYPE mask_type;
	IMP_ISP_COLOR_VALUE mask_value;
} IMPISP_MASK_BLOCK_PAR;
typedef struct { IMPISP_MASK_BLOCK_PAR mask_chx[3][4]; } IMPISPMASKAttr;
typedef enum { IMP_ISP_OSD_PIC_FILE, IMP_ISP_OSD_PIC_ARRAY } IMPISPOSDPicType;
typedef struct {
	uint8_t osd_enable;
	uint16_t osd_left, osd_top, osd_width, osd_height;
	char *osd_image;
	IMPISPOSDPicType osd_image_type;
	uint16_t osd_stride;
} IMPISPOSDPicAttr;
typedef struct {
	IMPISPPICTYPE osd_type;
	IMPISPARGBType osd_argb_type;
	IMPISPTuningOpsMode osd_pixel_alpha_disable;
	IMPISPOSDPicAttr pic[8];
} IMPISPOSDChxAttr;
typedef struct { IMPISPOSDChxAttr osd_chx[2]; } IMPISPOSDAttr;
typedef struct {
	int chx, pic_num;
	IMPISPPICTYPE osd_type;
	IMPISPARGBType osd_argb_type;
	IMPISPTuningOpsMode osd_pixel_alpha_disable;
	IMPISPOSDPicAttr pic;
} IMPISPSingleOSDAttr;
typedef IMPISPDrawAttr isp_draw_attr;
typedef IMPISPOSDPicAttr isp_osd_pic;
typedef IMPISPMASKAttr isp_mask_attr;
typedef IMPISPSingleOSDAttr isp_osd_single;
#else
typedef struct {
	uint8_t pinum;
	IMPISPDrawType type;
	IMPISP_MASK_TYPE color_type;
	union { IMPISPDrawWindAttr wind; IMPISPDrawRangAttr rang; IMPISPDrawLineAttr line; } cfg;
} IMPISPDrawBlockAttr;
typedef struct {
	uint8_t chx, pinum, mask_en;
	uint16_t mask_pos_top, mask_pos_left, mask_width, mask_height;
	IMPISP_MASK_TYPE mask_type;
	IMP_ISP_COLOR_VALUE mask_value;
} IMPISPMaskBlockAttr;
typedef struct {
	uint8_t pinum, osd_enable;
	uint16_t osd_left, osd_top, osd_width, osd_height;
	char *osd_image;
	uint16_t osd_stride;
} IMPISPOSDBlockAttr;
typedef struct {
	IMPISPPICTYPE osd_type;
	IMPISPARGBType osd_argb_type;
	IMPISPTuningOpsMode osd_pixel_alpha_disable;
} IMPISPOSDAttr;
typedef struct {
#ifdef CHIP_T23
	int chx, sensornum;
#endif
	IMPISPOSDAttr chnOSDAttr;
	IMPISPOSDBlockAttr pic;
} IMPISPOSDSingleAttr;
typedef IMPISPDrawBlockAttr isp_draw_attr;
typedef IMPISPOSDBlockAttr isp_osd_pic;
typedef IMPISPMaskBlockAttr isp_mask_attr;
typedef IMPISPOSDSingleAttr isp_osd_single;
#endif
typedef enum { ISP_OSD_REG_INV, ISP_OSD_REG_PIC } IMPISPOSDType;
typedef struct {
	IMPISPOSDType type;
	union { isp_osd_single stsinglepicAttr; };
} IMPIspOsdAttrAsm;

#if defined CHIP_T23		/* a second set of functions for the second sensor */
int IMP_ISP_Tuning_SetDrawBlock(IMPISPDrawBlockAttr *);
int IMP_ISP_Tuning_SetDrawBlock_Sec(IMPISPDrawBlockAttr *);
int IMP_ISP_Tuning_SetMaskBlock(IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_SetMaskBlock_Sec(IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_GetMaskBlock(IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_GetMaskBlock_Sec(IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_SetOSDAttr(IMPISPOSDAttr *);
int IMP_ISP_Tuning_SetOSDAttr_Sec(IMPISPOSDAttr *);
int IMP_ISP_Tuning_GetOSDAttr(IMPISPOSDAttr *);
int IMP_ISP_Tuning_GetOSDAttr_Sec(IMPISPOSDAttr *);
int IMP_ISP_Tuning_SetOSDBlock(IMPISPOSDBlockAttr *);
int IMP_ISP_Tuning_SetOSDBlock_Sec(IMPISPOSDBlockAttr *);
#elif defined CHIP_T41
int IMP_ISP_Tuning_SetDrawBlock(int sensor, IMPISPDrawBlockAttr *);
int IMP_ISP_Tuning_GetDrawBlock(int sensor, IMPISPDrawBlockAttr *);
int IMP_ISP_Tuning_SetMaskBlock(int sensor, IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_GetMaskBlock(int sensor, IMPISPMaskBlockAttr *);
int IMP_ISP_Tuning_SetOSDAttr(int sensor, IMPISPOSDAttr *);
int IMP_ISP_Tuning_GetOSDAttr(int sensor, IMPISPOSDAttr *);
int IMP_ISP_Tuning_SetOSDBlock(int sensor, IMPISPOSDBlockAttr *);
#else
int IMP_ISP_SetDrawAttr(int sensor, IMPISPDrawAttr *);
int IMP_ISP_GetDrawAttr(int sensor, IMPISPDrawAttr *);
int IMP_ISP_Tuning_SetMask(int sensor, IMPISPMASKAttr *);
int IMP_ISP_Tuning_GetMask(int sensor, IMPISPMASKAttr *);
int IMP_ISP_GetOSDAttr(int sensor, IMPISPOSDAttr *);
int IMP_ISP_SetSingleOSDAttr(int sensor, IMPISPSingleOSDAttr *);
#endif

/* ---- regions ---- */
enum {			/* T40 returns -1 */
	IMP_ERR_OSD_CHNID = 0x80020001, IMP_ERR_OSD_PARAM = 0x80020002, IMP_ERR_OSD_UNEXIST = 0x80020008,
	IMP_ERR_OSD_NULL_PTR = 0x80020010, IMP_ERR_OSD_NOT_CONFIG = 0x80020020, IMP_ERR_OSD_NOT_SUPPORT = 0x80020040,
	IMP_ERR_OSD_NOMEM = 0x80020100, IMP_ERR_OSD_RESOURCE_REQUEST = 0x80028000,
};
#define INVHANDLE (-1)
typedef int IMPRgnHandle;
typedef enum {
	OSD_REG_INV, OSD_REG_HORIZONTAL_LINE, OSD_REG_VERTICAL_LINE, OSD_REG_RECT, OSD_REG_FOUR_CORNER_RECT, OSD_REG_BITMAP, OSD_REG_COVER,
	OSD_REG_PIC, OSD_REG_PIC_RMEM, OSD_REG_SLASH, OSD_REG_ISP_PIC, OSD_REG_ISP_LINE_RECT, OSD_REG_ISP_COVER, OSD_REG_MOSAIC,
} IMPOsdRgnType;
typedef struct { uint32_t color, linewidth, linelength, rectlinelength; } lineRectData;
typedef struct { uint32_t color; } coverData;
typedef struct { void *pData; } picData;
typedef union { void *bitmapData; lineRectData lineRectData; coverData coverData; picData picData; } IMPOSDRgnAttrData;
#ifdef CHIP_T40
typedef struct { IMPISPDrawAttr stDrawAttr; IMPISPOSDAttr stpicAttr; IMPISPMASKAttr stCoverAttr; } IMPOSDIspDraw;
#else
typedef struct { IMPISPDrawBlockAttr stDrawAttr; IMPISPOSDBlockAttr stpicAttr; IMPISPMaskBlockAttr stCoverAttr; } IMPOSDIspDraw;
#endif
typedef struct { unsigned fontWidth, fontHeight; } IMPOSDFontSizeAttrData;
typedef struct {
	unsigned invertColorSwitch, luminance, length;
	IMPOSDFontSizeAttrData data;
	unsigned istimestamp;
#ifdef CHIP_T40
	unsigned colType[20];
#else
	unsigned colType[64];	/* T41: 20 in the SDK's header, but the library was built with 64; see copy_attr() */
#endif
} IMPOSDFontAttrData;
typedef struct { int x, y, mosaic_width, mosaic_height, frame_width, frame_height, mosaic_min_size; } IMPOSDMosaicAttr;
typedef struct {
	IMPOsdRgnType type;
	IMPRect rect;
	IMPLine line;
	IMPPixelFormat fmt;
	IMPOSDRgnAttrData data;
	IMPOSDIspDraw osdispdraw;
	IMPOSDFontAttrData fontData;
	IMPOSDMosaicAttr mosaicAttr;
} IMPOSDRgnAttr;
typedef struct { uint64_t ts, minus, plus; } IMPOSDRgnTimestamp;
typedef struct {
	int show;
	IMPPoint offPos;
	float scalex, scaley;
	int gAlphaEn, fgAlhpa, bgAlhpa, layer;
} IMPOSDGrpRgnAttr;
typedef struct { int status; } IMPOSDRgnCreateStat;
typedef struct { int status; } IMPOSDRgnRegisterStat;

typedef int (*OSD_Frame_CALLBACK)(int group, IMPFrameInfo *);	/* T41 */

/* ---- algorithms ---- */
typedef struct IMPIVSInterface IMPIVSInterface;
struct IMPIVSInterface {
	void *param;
	int paramSize;
	IMPPixelFormat pixfmt;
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
#endif
