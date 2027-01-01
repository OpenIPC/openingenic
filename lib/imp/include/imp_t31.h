/* SPDX-License-Identifier: MIT
 * Public types and functions of the T31 library as an application sees them: the interface our
 * replacement must keep byte for byte.  Taken by a script from the debug information of the SDK's headers
 * (names, layouts, values); "T40:" marks what the T40 SDK's headers have different.
 */
#ifndef IMP_T31_H
#define IMP_T31_H
#include <stdint.h>
#include <stdbool.h>
#include <sys/time.h>

/* ------------------------------ imp_common.h ------------------------------ */
typedef enum {
	DEV_ID_FS,
	DEV_ID_ENC,
	DEV_ID_DEC,
	DEV_ID_IVS,
	DEV_ID_OSD,
	DEV_ID_FG1DIRECT,
	DEV_ID_RESERVED_START,
	DEV_ID_RESERVED_END = 23,
	NR_MAX_DEVICES,
} IMPDeviceID;
typedef struct {
	IMPDeviceID deviceID;
	int groupID;
	int outputID;
} IMPCell;
/* T40: different (48 bytes there) */
typedef struct {
	int index;
	int pool_idx;
	uint32_t width;
	uint32_t height;
	uint32_t pixfmt;
	uint32_t size;
	uint32_t phyAddr;
	uint32_t virAddr;
	int64_t timeStamp;
	uint32_t priv[0];
} IMPFrameInfo;
typedef struct {
	uint64_t ts;
	uint64_t minus;
	uint64_t plus;
} IMPFrameTimestamp;
typedef enum {
	PT_JPEG,
	PT_H264,
	PT_H265,
} IMPPayloadType;
/* T40: different (4 bytes there) */
typedef enum {
	PIX_FMT_YUV420P,
	PIX_FMT_YUYV422,
	PIX_FMT_UYVY422,
	PIX_FMT_YUV422P,
	PIX_FMT_YUV444P,
	PIX_FMT_YUV410P,
	PIX_FMT_YUV411P,
	PIX_FMT_GRAY8,
	PIX_FMT_MONOWHITE,
	PIX_FMT_MONOBLACK,
	PIX_FMT_NV12,
	PIX_FMT_NV21,
	PIX_FMT_RGB24,
	PIX_FMT_BGR24,
	PIX_FMT_ARGB,
	PIX_FMT_RGBA,
	PIX_FMT_ABGR,
	PIX_FMT_BGRA,
	PIX_FMT_RGB565BE,
	PIX_FMT_RGB565LE,
	PIX_FMT_RGB555BE,
	PIX_FMT_RGB555LE,
	PIX_FMT_BGR565BE,
	PIX_FMT_BGR565LE,
	PIX_FMT_BGR555BE,
	PIX_FMT_BGR555LE,
	PIX_FMT_0RGB,
	PIX_FMT_RGB0,
	PIX_FMT_0BGR,
	PIX_FMT_BGR0,
	PIX_FMT_BAYER_BGGR8,
	PIX_FMT_BAYER_RGGB8,
	PIX_FMT_BAYER_GBRG8,
	PIX_FMT_BAYER_GRBG8,
	PIX_FMT_RAW,
	PIX_FMT_HSV,
	PIX_FMT_NB,
} IMPPixelFormat;
typedef struct {
	int x;
	int y;
} IMPPoint;
typedef struct {
	IMPPoint p0;
	IMPPoint p1;
} IMPRect;

/* ------------------------------ imp_system.h ------------------------------ */
typedef struct {
	char aVersion[64];
} IMPVersion;

/* ------------------------------ imp_isp.h ------------------------------ */
typedef enum {
	TX_SENSOR_CONTROL_INTERFACE_I2C = 1,
	TX_SENSOR_CONTROL_INTERFACE_SPI,
} IMPSensorControlBusType;
typedef struct {
	char type[20];
	int addr;
	int i2c_adapter_id;
} IMPI2CInfo;
typedef struct {
	char modalias[32];
	int bus_num;
} IMPSPIInfo;
/* T40: different (100 bytes there) */
typedef struct {
	char name[32];
	IMPSensorControlBusType cbus_type;
	union {
		IMPI2CInfo i2c;
		IMPSPIInfo spi;
	};
	unsigned short rst_gpio;
	unsigned short pwdn_gpio;
	unsigned short power_gpio;
} IMPSensorInfo;
typedef enum {
	IMPISP_TUNING_OPS_MODE_DISABLE,
	IMPISP_TUNING_OPS_MODE_ENABLE,
	IMPISP_TUNING_OPS_MODE_BUTT,
} IMPISPTuningOpsMode;
typedef enum {
	IMPISP_TUNING_OPS_TYPE_AUTO,
	IMPISP_TUNING_OPS_TYPE_MANUAL,
	IMPISP_TUNING_OPS_TYPE_BUTT,
} IMPISPTuningOpsType;
/* T40: not there */
typedef struct {
	unsigned int zone[15][15];
} IMPISPZone;
/* T40: different (60 bytes there) */
typedef struct {
	int chan;
	int scaler_enable;
	int scaler_outwidth;
	int scaler_outheight;
	int crop_enable;
	int crop_left;
	int crop_top;
	int crop_width;
	int crop_height;
} IMPISPAutoZoom;
/* T40: different (8 bytes there) */
typedef enum {
	IMPISP_ANTIFLICKER_DISABLE,
	IMPISP_ANTIFLICKER_50HZ,
	IMPISP_ANTIFLICKER_60HZ,
	IMPISP_ANTIFLICKER_BUTT,
} IMPISPAntiflickerAttr;
/* T40: different (4 bytes there) */
typedef enum {
	IMPISP_RUNNING_MODE_DAY,
	IMPISP_RUNNING_MODE_NIGHT,
	IMPISP_RUNNING_MODE_BUTT,
} IMPISPRunningMode;
/* T40: not there */
typedef struct {
	uint16_t gamma[129];
} IMPISPGamma;
/* T40: not there */
enum isp_core_expr_mode {
	ISP_CORE_EXPR_MODE_AUTO,
	ISP_CORE_EXPR_MODE_MANUAL,
};
/* T40: not there */
enum isp_core_expr_unit {
	ISP_CORE_EXPR_UNIT_LINE,
	ISP_CORE_EXPR_UNIT_US,
};
/* T40: not there */
union isp_core_expr_attr {
	struct {
		enum isp_core_expr_mode mode;
		enum isp_core_expr_unit unit;
		uint16_t time;
	} s_attr;
	struct {
		enum isp_core_expr_mode mode;
		uint16_t integration_time;
		uint16_t integration_time_min;
		uint16_t integration_time_max;
		uint16_t one_line_expr_in_us;
	} g_attr;
};
/* T40: not there */
typedef union isp_core_expr_attr IMPISPExpr;
/* T40: not there */
union isp_core_ae_roi_select {
	struct {
		unsigned int endy : 8;
		unsigned int endx : 8;
		unsigned int starty : 8;
		unsigned int startx : 8;
	};
	uint32_t value;
};
/* T40: not there */
typedef union isp_core_ae_roi_select IMPISPAERoi;
/* T40: not there */
enum isp_core_wb_mode {
	ISP_CORE_WB_MODE_AUTO,
	ISP_CORE_WB_MODE_MANUAL,
	ISP_CORE_WB_MODE_DAY_LIGHT,
	ISP_CORE_WB_MODE_CLOUDY,
	ISP_CORE_WB_MODE_INCANDESCENT,
	ISP_CORE_WB_MODE_FLOURESCENT,
	ISP_CORE_WB_MODE_TWILIGHT,
	ISP_CORE_WB_MODE_SHADE,
	ISP_CORE_WB_MODE_WARM_FLOURESCENT,
	ISP_CORE_WB_MODE_CUSTOM,
};
/* T40: different (76 bytes there) */
struct isp_core_wb_attr {
	enum isp_core_wb_mode mode;
	uint16_t rgain;
	uint16_t bgain;
};
/* T40: not there */
typedef struct isp_core_wb_attr IMPISPWB;
/* T40: not there */
typedef struct {
	IMPISPTuningOpsMode ClusterEn;
	IMPISPTuningOpsMode ToleranceEn;
	unsigned int tolerance_th;
	unsigned int awb_cluster[7];
} IMPISPAWBCluster;
/* T40: not there */
typedef struct {
	unsigned int trend_array[6];
} IMPISPAWBCtTrend;
/* T40: not there */
struct isp_core_rgb_coefft_wb_attr {
	unsigned short rgb_coefft_wb_r;
	unsigned short rgb_coefft_wb_g;
	unsigned short rgb_coefft_wb_b;
};
/* T40: not there */
typedef struct isp_core_rgb_coefft_wb_attr IMPISPCOEFFTWB;
/* T40: not there */
typedef struct {
	uint32_t ev;
	uint32_t expr_us;
	uint32_t ev_log2;
	uint32_t again;
	uint32_t dgain;
	uint32_t gain_log2;
} IMPISPEVAttr;
/* T40: not there */
typedef enum {
	IMPISP_TUNING_MODE_AUTO,
	IMPISP_TUNING_MODE_MANUAL,
	IMPISP_TUNING_MODE_RANGE,
	IMPISP_TUNING_MODE_BUTT,
} IMPISPTuningMode;
typedef struct {
	unsigned char weight[15][15];
} IMPISPWeight;
/* T40: not there */
typedef struct {
	unsigned char zone_r[225];
	unsigned char zone_g[225];
	unsigned char zone_b[225];
} IMPISPAWBZone;
/* T40: not there */
typedef enum {
	IMPISP_AWB_ALGO_NORMAL,
	IMPISP_AWB_ALGO_GRAYWORLD,
	IMPISP_AWB_ALGO_REWEIGHT,
} IMPISPAWBAlgo;
/* T40: not there */
typedef struct {
	unsigned char ae_histhresh[4];
	unsigned short ae_hist[5];
	unsigned char ae_stat_nodeh;
	unsigned char ae_stat_nodev;
} IMPISPAEHist;
/* T40: not there */
typedef struct {
	unsigned int ae_hist[256];
} IMPISPAEHistOrigin;
/* T40: not there */
struct isp_core_awb_sta_info {
	unsigned short r_gain;
	unsigned short b_gain;
	unsigned int awb_sum;
};
/* T40: not there */
enum isp_core_awb_stats_mode {
	IMPISP_AWB_STATS_LEGACY_MODE,
	IMPISP_AWB_STATS_CURRENT_MODE,
	IMPISP_AWB_STATS_MODE_BUTT,
};
/* T40: not there */
typedef struct {
	struct isp_core_awb_sta_info awb_stat;
	enum isp_core_awb_stats_mode awb_stats_mode;
	unsigned short awb_whitelevel;
	unsigned short awb_blacklevel;
	unsigned short cr_ref_max;
	unsigned short cr_ref_min;
	unsigned short cb_ref_max;
	unsigned short cb_ref_min;
	unsigned char awb_stat_nodeh;
	unsigned char awb_stat_nodev;
} IMPISPAWBHist;
/* T40: not there */
struct isp_core_af_sta_info {
	unsigned int af_metrics;
	unsigned int af_metrics_alt;
};
/* T40: not there */
typedef struct {
	struct isp_core_af_sta_info af_stat;
	unsigned char af_enable;
	unsigned char af_metrics_shift;
	unsigned short af_delta;
	unsigned short af_theta;
	unsigned short af_hilight_th;
	unsigned short af_alpha_alt;
	unsigned char af_hstart;
	unsigned char af_vstart;
	unsigned char af_stat_nodeh;
	unsigned char af_stat_nodev;
	unsigned char af_frame_num;
} IMPISPAFHist;
/* T40: different (24 bytes there) */
typedef struct {
	uint32_t timeout;
	uint64_t cnt;
} IMPISPWaitFrameAttr;
/* T40: not there */
typedef struct {
	unsigned int min_it;
	unsigned int min_again;
	unsigned int min_it_short;
	unsigned int min_again_short;
} IMPISPAEMin;
/* T40: not there */
typedef struct {
	unsigned int at_list[10];
} IMPISPAETargetList;
/* T40: different (4 bytes there) */
typedef union {
	unsigned int key;
	struct {
		unsigned int bitBypassBLC : 1;
		unsigned int bitBypassGIB : 1;
		unsigned int bitBypassAG : 1;
		unsigned int bitBypassWDR : 1;
		unsigned int bitBypassDPC : 1;
		unsigned int bitBypassRDNS : 1;
		unsigned int bitBypassLSC : 1;
		unsigned int bitBypassADR : 1;
		unsigned int bitBypassDMSC : 1;
		unsigned int bitBypassCCM : 1;
		unsigned int bitBypassGAMMA : 1;
		unsigned int bitBypassDEFOG : 1;
		unsigned int bitBypassCSC : 1;
		unsigned int bitBypassCLM : 1;
		unsigned int bitBypassSP : 1;
		unsigned int bitBypassYDNS : 1;
		unsigned int bitBypassBCSH : 1;
		unsigned int bitBypassSDNS : 1;
		unsigned int bitBypassHLDC : 1;
		unsigned int bitRsv : 12;
		unsigned int bitBypassMDNS : 1;
	};
} IMPISPModuleCtl;
/* T40: not there */
typedef struct {
	bool fcrop_enable;
	unsigned int fcrop_top;
	unsigned int fcrop_left;
	unsigned int fcrop_width;
	unsigned int fcrop_height;
} IMPISPFrontCrop;
/* T40: different (4 bytes there) */
typedef enum {
	IMPISP_FLIP_NORMAL_MODE,
	IMPISP_FLIP_H_MODE,
	IMPISP_FLIP_V_MODE,
	IMPISP_FLIP_HV_MODE,
	IMPISP_FLIP_MODE_BUTT,
} IMPISPHVFLIP;
typedef enum {
	IMPISP_MASK_TYPE_RGB,
	IMPISP_MASK_TYPE_YUV,
} IMPISP_MASK_TYPE;
/* T40: not there */
union mask_value {
	struct {
		unsigned char Red;
		unsigned char Green;
		unsigned char Blue;
	} mask_rgb;
	struct {
		unsigned char y_value;
		unsigned char u_value;
		unsigned char v_value;
	} mask_ayuv;
};
/* T40: not there */
typedef union mask_value IMP_ISP_MASK_VALUE;
/* T40: different (24 bytes there) */
struct isp_mask_block_par {
	unsigned char mask_en;
	unsigned short mask_pos_top;
	unsigned short mask_pos_left;
	unsigned short mask_width;
	unsigned short mask_height;
	IMP_ISP_MASK_VALUE mask_value;
};
/* T40: different (24 bytes there) */
typedef struct isp_mask_block_par IMPISP_MASK_BLOCK_PAR;
/* T40: different (288 bytes there) */
typedef struct {
	IMPISP_MASK_BLOCK_PAR chn0[4];
	IMPISP_MASK_BLOCK_PAR chn1[4];
	IMPISP_MASK_BLOCK_PAR chn2[4];
	IMPISP_MASK_TYPE mask_type;
} IMPISPMASKAttr;
typedef struct {
	unsigned int hts;
	unsigned int vts;
	unsigned int fps;
	unsigned int width;
	unsigned int height;
} IMPISPSENSORAttr;
typedef struct {
	IMPISPTuningOpsMode ManualEn;
	IMPISPTuningOpsMode SatEn;
	float ColorMatrix[9];
} IMPISPCCMAttr;
/* T40: not there */
typedef struct {
	IMPISPTuningOpsMode AeFreezenEn;
	IMPISPTuningOpsMode AeItManualEn;
	unsigned int AeIt;
	IMPISPTuningOpsMode AeAGainManualEn;
	unsigned int AeAGain;
	IMPISPTuningOpsMode AeDGainManualEn;
	unsigned int AeDGain;
	IMPISPTuningOpsMode AeIspDGainManualEn;
	unsigned int AeIspDGain;
	IMPISPTuningOpsMode AeWdrShortFreezenEn;
	IMPISPTuningOpsMode AeWdrShortItManualEn;
	unsigned int AeWdrShortIt;
	IMPISPTuningOpsMode AeWdrShortAGainManualEn;
	unsigned int AeWdrShortAGain;
	IMPISPTuningOpsMode AeWdrShortDGainManualEn;
	unsigned int AeWdrShortDGain;
	IMPISPTuningOpsMode AeWdrShortIspDGainManualEn;
	unsigned int AeWdrShortIspDGain;
} IMPISPAEAttr;
/* T40: not there */
typedef struct {
	bool stable;
	unsigned int target;
	unsigned int ae_mean;
} IMPISPAEState;
/* T40: not there */
typedef enum {
	IMP_ISP_SCALER_METHOD_FITTING_CURVE,
	IMP_ISP_SCALER_METHOD_FIXED_WEIGHT,
	IMP_ISP_SCALER_METHOD_BUTT,
} IMPISPScalerMethod;
/* T40: not there */
typedef struct {
	unsigned char channel;
	IMPISPScalerMethod method;
	unsigned char level;
} IMPISPScalerLv;
/* T40: different (128 bytes there) */
typedef struct {
	enum isp_core_expr_unit AeIntegrationTimeUnit;
	uint32_t AeIntegrationTime;
	uint32_t AeAGain;
	uint32_t AeDGain;
	uint32_t AeIspDGain;
	uint32_t AeMinIntegrationTime;
	uint32_t AeMinAGain;
	uint32_t AeMinDgain;
	uint32_t AeMinIspDGain;
	uint32_t AeMaxIntegrationTime;
	uint32_t AeMaxAGain;
	uint32_t AeMaxDgain;
	uint32_t AeMaxIspDGain;
	uint32_t AeShortIntegrationTime;
	uint32_t AeShortAGain;
	uint32_t AeShortDGain;
	uint32_t AeShortIspDGain;
	uint32_t AeShortMinIntegrationTime;
	uint32_t AeShortMinAGain;
	uint32_t AeShortMinDgain;
	uint32_t AeShortMinIspDGain;
	uint32_t AeShortMaxIntegrationTime;
	uint32_t AeShortMaxAGain;
	uint32_t AeShortMaxDgain;
	uint32_t AeShortMaxIspDGain;
	uint32_t fps;
	IMPISPAEHist AeStatis;
} IMPISPAeInitAttr;
/* T40: different (1994 bytes there) */
typedef struct {
	IMPISPZone ae_zone;
	IMPISPAEHistOrigin ae_hist_256bin;
	IMPISPAEHist ae_hist;
	enum isp_core_expr_unit AeIntegrationTimeUnit;
	uint32_t AeIntegrationTime;
	uint32_t AeAGain;
	uint32_t AeDGain;
	uint32_t AeIspDGain;
	uint32_t AeShortIntegrationTime;
	uint32_t AeShortAGain;
	uint32_t AeShortDGain;
	uint32_t AeShortIspDGain;
	uint32_t Wdr_mode;
	IMPISPSENSORAttr sensor_attr;
} IMPISPAeInfo;
typedef struct {
	uint32_t change;
	enum isp_core_expr_unit AeIntegrationTimeUnit;
	uint32_t AeIntegrationTime;
	uint32_t AeAGain;
	uint32_t AeDGain;
	uint32_t AeIspDGain;
	uint32_t AeShortIntegrationTime;
	uint32_t AeShortAGain;
	uint32_t AeShortDGain;
	uint32_t AeShortIspDGain;
	uint32_t luma;
	uint32_t luma_scence;
} IMPISPAeAttr;
typedef enum {
	IMPISP_AE_NOTIFY_FPS_CHANGE,
} IMPISPAeNotify;
typedef struct {
	void *priv_data;
	int (*open)(void *, IMPISPAeInitAttr *);
	void (*close)(void *);
	void (*handle)(void *, const IMPISPAeInfo *, IMPISPAeAttr *);
	int (*notify)(void *, IMPISPAeNotify, void *);
} IMPISPAeAlgoFunc;
/* T40: different (2724 bytes there) */
typedef struct {
	uint32_t cur_r_gain;
	uint32_t cur_b_gain;
	uint32_t r_gain_statis;
	uint32_t b_gain_statis;
	uint32_t r_gain_wei_statis;
	uint32_t b_gain_wei_statis;
	IMPISPAWBZone awb_statis;
} __attribute__((packed)) IMPISPAwbInfo;
typedef struct {
	uint32_t change;
	uint32_t r_gain;
	uint32_t b_gain;
	uint32_t ct;
} IMPISPAwbAttr;
typedef enum {
	IMPISP_AWB_NOTIFY_MODE_CHANGE,
} IMPISPAwbNotify;
typedef struct {
	void *priv_data;
	int (*open)(void *);
	void (*close)(void *);
	void (*handle)(void *, const IMPISPAwbInfo *, IMPISPAwbAttr *);
	int (*notify)(void *, IMPISPAwbNotify, void *);
} IMPISPAwbAlgoFunc;
/* T40: not there */
typedef struct {
	unsigned int black_level_r;
	unsigned int black_level_gr;
	unsigned int black_level_gb;
	unsigned int black_level_b;
	unsigned int black_level_ir;
} IMPISPBlcAttr;
/* T40: not there */
typedef enum {
	ISP_CSC_CG_BT601_FULL,
	ISP_CSC_CG_BT601_CLIP,
	ISP_CSC_CG_BT709_FULL,
	ISP_CSC_CG_BT709_CLIP,
	ISP_CSC_CG_USER,
	IMP_CSC_CG_BUTT,
} IMPISPCscCgMode;
/* T40: not there */
typedef struct {
	int csc_coef[9];
	int csc_offset[2];
	int csc_y_clip[2];
	int csc_c_clip[2];
} IMPISPCscParam;
/* T40: not there */
typedef struct {
	IMPISPCscCgMode mode;
	IMPISPCscParam csc_par;
} IMPISPCscAttr;
typedef enum {
	IMPISP_WDR_OUTPUT_MODE_FUS_FRAME,
	IMPISP_WDR_OUTPUT_MODE_LONG_FRAME,
	IMPISP_WDR_OUTPUT_MODE_SHORT_FRAME,
	IMPISP_WDR_OUTPUT_MODE_BUTT,
} IMPISPWdrOutputMode;
typedef struct {
	IMPISPTuningOpsMode enable;
	uint8_t lsize;
	uint32_t fmark;
} IMPISPFrameDrop;
typedef struct {
	IMPISPFrameDrop fdrop[3];
} IMPISPFrameDropAttr;
/* T40: different (3 bytes there) */
typedef struct {
	IMPISPTuningOpsMode mode;
	uint8_t range_low;
	uint8_t range_high;
} IMPISPFixedContrastAttr;
/* T40: not there */
typedef struct {
	uint16_t gpio_num[10];
	uint16_t gpio_sta[10];
	uint16_t free;
} IMPISPGPIO;

/* ------------------------------ imp_framesource.h ------------------------------ */
typedef struct {
	int enable;
	int left;
	int top;
	int width;
	int height;
} IMPFSChnCrop;
typedef struct {
	int enable;
	int outwidth;
	int outheight;
} IMPFSChnScaler;
typedef enum {
	FS_PHY_CHANNEL,
	FS_EXT_CHANNEL,
} IMPFSChnType;
typedef enum {
	FIFO_CACHE_PRIORITY,
	FIFO_DATA_PRIORITY,
} IMPFSChnFifoType;
/* T40: not there */
typedef enum {
	IMP_FSCHANNEL_STATE_CLOSE,
	IMP_FSCHANNEL_STATE_OPEN,
	IMP_FSCHANNEL_STATE_RUN,
} IMPFSChannelState;
typedef struct {
	int maxdepth;
	IMPFSChnFifoType type;
} IMPFSChnFifoAttr;
/* T40: different (100 bytes there) */
typedef struct {
	int picWidth;
	int picHeight;
	IMPPixelFormat pixFmt;
	IMPFSChnCrop crop;
	IMPFSChnScaler scaler;
	int outFrmRateNum;
	int outFrmRateDen;
	int nrVBs;
	IMPFSChnType type;
} IMPFSChnAttr;

/* ------------------------------ imp_encoder.h ------------------------------ */
typedef enum {
	IMP_H264_NAL_UNKNOWN,
	IMP_H264_NAL_SLICE,
	IMP_H264_NAL_SLICE_DPA,
	IMP_H264_NAL_SLICE_DPB,
	IMP_H264_NAL_SLICE_DPC,
	IMP_H264_NAL_SLICE_IDR,
	IMP_H264_NAL_SEI,
	IMP_H264_NAL_SPS,
	IMP_H264_NAL_PPS,
	IMP_H264_NAL_AUD,
	IMP_H264_NAL_FILLER = 12,
} IMPEncoderH264NaluType;
typedef enum {
	IMP_H265_NAL_SLICE_TRAIL_N,
	IMP_H265_NAL_SLICE_TRAIL_R,
	IMP_H265_NAL_SLICE_TSA_N,
	IMP_H265_NAL_SLICE_TSA_R,
	IMP_H265_NAL_SLICE_STSA_N,
	IMP_H265_NAL_SLICE_STSA_R,
	IMP_H265_NAL_SLICE_RADL_N,
	IMP_H265_NAL_SLICE_RADL_R,
	IMP_H265_NAL_SLICE_RASL_N,
	IMP_H265_NAL_SLICE_RASL_R,
	IMP_H265_NAL_SLICE_BLA_W_LP = 16,
	IMP_H265_NAL_SLICE_BLA_W_RADL,
	IMP_H265_NAL_SLICE_BLA_N_LP,
	IMP_H265_NAL_SLICE_IDR_W_RADL,
	IMP_H265_NAL_SLICE_IDR_N_LP,
	IMP_H265_NAL_SLICE_CRA,
	IMP_H265_NAL_VPS = 32,
	IMP_H265_NAL_SPS,
	IMP_H265_NAL_PPS,
	IMP_H265_NAL_AUD,
	IMP_H265_NAL_EOS,
	IMP_H265_NAL_EOB,
	IMP_H265_NAL_FILLER_DATA,
	IMP_H265_NAL_PREFIX_SEI,
	IMP_H265_NAL_SUFFIX_SEI,
	IMP_H265_NAL_INVALID = 64,
} IMPEncoderH265NaluType;
typedef union {
	IMPEncoderH264NaluType h264NalType;
	IMPEncoderH265NaluType h265NalType;
} IMPEncoderNalType;
typedef enum {
	IMP_ENC_SLICE_SI = 4,
	IMP_ENC_SLICE_SP = 3,
	IMP_ENC_SLICE_GOLDEN = 3,
	IMP_ENC_SLICE_I = 2,
	IMP_ENC_SLICE_P = 1,
	IMP_ENC_SLICE_B = 0,
	IMP_ENC_SLICE_CONCEAL = 6,
	IMP_ENC_SLICE_SKIP,
	IMP_ENC_SLICE_REPEAT,
	IMP_ENC_SLICE_MAX_ENUM,
} IMPEncoderSliceType;
typedef struct {
	uint32_t offset;
	uint32_t length;
	int64_t timestamp;
	bool frameEnd;
	IMPEncoderNalType nalType;
	IMPEncoderSliceType sliceType;
} IMPEncoderPack;
/* T40: not there */
typedef struct {
	int32_t iNumBytes;
	uint32_t uNumIntra;
	uint32_t uNumSkip;
	uint32_t uNumCU8x8;
	uint32_t uNumCU16x16;
	uint32_t uNumCU32x32;
	uint32_t uNumCU64x64;
	int16_t iSliceQP;
	int16_t iMinQP;
	int16_t iMaxQP;
	uint8_t isVI;
} IMPEncoderStreamInfo;
/* T40: not there */
typedef struct {
	int32_t iNumBytes;
	int16_t iQPfactor;
} IMPEncoderJpegInfo;
/* T40: different (24 bytes there) */
typedef struct {
	uint32_t phyAddr;
	uint32_t virAddr;
	uint32_t streamSize;
	IMPEncoderPack *pack;
	uint32_t packCount;
	uint32_t seq;
	union {
		IMPEncoderStreamInfo streamInfo;
		IMPEncoderJpegInfo jpegInfo;
	};
} IMPEncoderStream;
typedef enum {
	IMP_ENC_TYPE_AVC,
	IMP_ENC_TYPE_HEVC,
	IMP_ENC_TYPE_JPEG = 4,
} IMPEncoderEncType;
typedef enum {
	IMP_ENC_PROFILE_AVC_BASELINE = 66,
	IMP_ENC_PROFILE_AVC_MAIN = 77,
	IMP_ENC_PROFILE_AVC_HIGH = 100,
	IMP_ENC_PROFILE_HEVC_MAIN = 16777217,
	IMP_ENC_PROFILE_JPEG = 67108864,
} IMPEncoderProfile;
typedef enum {
	IMP_ENC_PIC_FORMAT_400_8BITS = 136,
	IMP_ENC_PIC_FORMAT_420_8BITS = 392,
	IMP_ENC_PIC_FORMAT_422_8BITS = 648,
} IMPEncoderPicFormat;
/* T40: different (4 bytes there) */
typedef enum {
	IMP_ENC_OPT_QP_TAB_RELATIVE = 1,
	IMP_ENC_OPT_FIX_PREDICTOR,
	IMP_ENC_OPT_CUSTOM_LDA = 4,
	IMP_ENC_OPT_ENABLE_AUTO_QP = 8,
	IMP_ENC_OPT_ADAPT_AUTO_QP = 16,
	IMP_ENC_OPT_COMPRESS = 32,
	IMP_ENC_OPT_FORCE_REC = 64,
	IMP_ENC_OPT_FORCE_MV_OUT = 128,
	IMP_ENC_OPT_HIGH_FREQ = 8192,
	IMP_ENC_OPT_SRD = 32768,
	IMP_ENC_OPT_FORCE_MV_CLIP = 131072,
	IMP_ENC_OPT_RDO_COST_MODE = 262144,
} IMPEncoderEncOptions;
typedef enum {
	IMP_ENC_TOOL_WPP = 1,
	IMP_ENC_TOOL_TILE,
	IMP_ENC_TOOL_LF = 4,
	IMP_ENC_TOOL_LF_X_SLICE = 8,
	IMP_ENC_TOOL_LF_X_TILE = 16,
	IMP_ENC_TOOL_SCL_LST = 32,
	IMP_ENC_TOOL_CONST_INTRA_PRED = 64,
	IMP_ENC_TOOL_TRANSFO_SKIP = 128,
	IMP_ENC_TOOL_PCM = 2048,
} IMPEncoderEncTools;
typedef struct {
	bool enable;
	uint32_t x;
	uint32_t y;
	uint32_t w;
	uint32_t h;
} IMPEncoderCropCfg;
/* T40: not there */
typedef enum {
	IMP_ENC_ENTROPY_MODE_CAVLC = 1,
	IMP_ENC_ENTROPY_MODE_CABAC,
} IMPEncoderEntropyMode;
typedef struct {
	IMPEncoderProfile eProfile;
	uint8_t uLevel;
	uint8_t uTier;
	uint16_t uWidth;
	uint16_t uHeight;
	IMPEncoderPicFormat ePicFormat;
	uint32_t eEncOptions;
	uint32_t eEncTools;
	IMPEncoderCropCfg crop;
} IMPEncoderEncAttr;
typedef enum {
	IMP_ENC_GOP_CTRL_MODE_DEFAULT = 2,
	IMP_ENC_GOP_CTRL_MODE_PYRAMIDAL = 4,
	IMP_ENC_GOP_CTRL_MODE_SMARTP = 254,
	IMP_ENC_GOP_CTRL_MAX_ENUM,
} IMPEncoderGopCtrlMode;
/* T40: different (24 bytes there) */
typedef struct {
	IMPEncoderGopCtrlMode uGopCtrlMode;
	uint16_t uGopLength;
	uint16_t uNotifyUserLTInter;
	uint32_t uMaxSameSenceCnt;
	bool bEnableLT;
	uint32_t uFreqLT;
	bool bLTRC;
} IMPEncoderGopAttr;
typedef enum {
	IMP_ENC_RC_MODE_FIXQP,
	IMP_ENC_RC_MODE_CBR,
	IMP_ENC_RC_MODE_VBR,
	IMP_ENC_RC_MODE_CAPPED_VBR = 4,
	IMP_ENC_RC_MODE_CAPPED_QUALITY = 8,
	IMP_ENC_RC_MODE_INVALID = 255,
} IMPEncoderRcMode;
enum IMPEncoderRcOptions {
	IMP_ENC_RC_OPT_NONE,
	IMP_ENC_RC_SCN_CHG_RES,
	IMP_ENC_RC_DELAYED,
	IMP_ENC_RC_STATIC_SCENE = 4,
	IMP_ENC_RC_ENABLE_SKIP = 8,
	IMP_ENC_RC_OPT_SC_PREVENTION = 16,
	IMP_ENC_RC_MAX_ENUM,
};
typedef struct {
	int16_t iInitialQP;
} IMPEncoderAttrFixQP;
typedef struct {
	uint32_t uTargetBitRate;
	int16_t iInitialQP;
	int16_t iMinQP;
	int16_t iMaxQP;
	int16_t iIPDelta;
	int16_t iPBDelta;
	uint32_t eRcOptions;
	uint32_t uMaxPictureSize;
} IMPEncoderAttrCbr;
typedef struct {
	uint32_t uTargetBitRate;
	uint32_t uMaxBitRate;
	int16_t iInitialQP;
	int16_t iMinQP;
	int16_t iMaxQP;
	int16_t iIPDelta;
	int16_t iPBDelta;
	uint32_t eRcOptions;
	uint32_t uMaxPictureSize;
} IMPEncoderAttrVbr;
typedef struct {
	uint32_t uTargetBitRate;
	uint32_t uMaxBitRate;
	int16_t iInitialQP;
	int16_t iMinQP;
	int16_t iMaxQP;
	int16_t iIPDelta;
	int16_t iPBDelta;
	uint32_t eRcOptions;
	uint32_t uMaxPictureSize;
	uint16_t uMaxPSNR;
} IMPEncoderAttrCappedVbr;
typedef IMPEncoderAttrCappedVbr IMPEncoderAttrCappedQuality;
typedef struct {
	IMPEncoderRcMode rcMode;
	union {
		IMPEncoderAttrFixQP attrFixQp;
		IMPEncoderAttrCbr attrCbr;
		IMPEncoderAttrVbr attrVbr;
		IMPEncoderAttrCappedVbr attrCappedVbr;
		IMPEncoderAttrCappedQuality attrCappedQuality;
	};
} IMPEncoderAttrRcMode;
typedef struct {
	uint32_t frmRateNum;
	uint32_t frmRateDen;
} IMPEncoderFrmRate;
typedef struct {
	IMPEncoderAttrRcMode attrRcMode;
	IMPEncoderFrmRate outFrmRate;
} IMPEncoderRcAttr;
/* T40: different (112 bytes there) */
typedef struct {
	IMPEncoderEncAttr encAttr;
	IMPEncoderRcAttr rcAttr;
	IMPEncoderGopAttr gopAttr;
} IMPEncoderChnAttr;
typedef struct {
	bool registered;
	uint32_t leftPics;
	uint32_t leftStreamBytes;
	uint32_t leftStreamFrames;
	uint32_t curPacks;
	uint32_t work_done;
} IMPEncoderChnStat;

/* ------------------------------ imp_osd.h ------------------------------ */
typedef int IMPRgnHandle;
/* T40: different (4 bytes there) */
typedef enum {
	OSD_BLACK = 4278190080,
	OSD_WHITE = 4294967295,
	OSD_RED = 4294901760,
	OSD_GREEN = 4278255360,
	OSD_BLUE = 4278190335,
} IMPOsdColour;
/* T40: different (4 bytes there) */
typedef enum {
	OSD_REG_INV,
	OSD_REG_LINE,
	OSD_REG_RECT,
	OSD_REG_BITMAP,
	OSD_REG_COVER,
	OSD_REG_PIC,
	OSD_REG_PIC_RMEM,
} IMPOsdRgnType;
/* T40: different (16 bytes there) */
typedef struct {
	uint32_t color;
	uint32_t linewidth;
} lineRectData;
typedef struct {
	uint32_t color;
} coverData;
typedef struct {
	void *pData;
} picData;
/* T40: different (16 bytes there) */
typedef union {
	void *bitmapData;
	lineRectData lineRectData;
	coverData coverData;
	picData picData;
} IMPOSDRgnAttrData;
/* T40: different (1772 bytes there) */
typedef struct {
	IMPOsdRgnType type;
	IMPRect rect;
	IMPPixelFormat fmt;
	IMPOSDRgnAttrData data;
} IMPOSDRgnAttr;
typedef struct {
	uint64_t ts;
	uint64_t minus;
	uint64_t plus;
} IMPOSDRgnTimestamp;
typedef struct {
	int show;
	IMPPoint offPos;
	float scalex;
	float scaley;
	int gAlphaEn;
	int fgAlhpa;
	int bgAlhpa;
	int layer;
} IMPOSDGrpRgnAttr;

/* ------------------------------ imp_ivs.h ------------------------------ */
/* T40: different (52 bytes there) */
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

/* ------------------------------ imp_ivs_move.h ------------------------------ */
/* T40: different (1104 bytes there) */
typedef struct {
	int sense[52];
	int skipFrameCnt;
	IMPFrameInfo frameInfo;
	IMPRect roiRect[52];
	int roiRectCnt;
} IMP_IVS_MoveParam;
typedef struct {
	int retRoi[52];
} IMP_IVS_MoveOutput;

/* ------------------------------ imp_audio.h ------------------------------ */
typedef enum {
	BLOCK,
	NOBLOCK,
} IMPBlock;
typedef enum {
	AUDIO_SAMPLE_RATE_8000 = 8000,
	AUDIO_SAMPLE_RATE_16000 = 16000,
	AUDIO_SAMPLE_RATE_24000 = 24000,
	AUDIO_SAMPLE_RATE_32000 = 32000,
	AUDIO_SAMPLE_RATE_44100 = 44100,
	AUDIO_SAMPLE_RATE_48000 = 48000,
	AUDIO_SAMPLE_RATE_96000 = 96000,
} IMPAudioSampleRate;
typedef enum {
	AUDIO_BIT_WIDTH_16 = 16,
} IMPAudioBitWidth;
typedef enum {
	AUDIO_SOUND_MODE_MONO = 1,
	AUDIO_SOUND_MODE_STEREO,
} IMPAudioSoundMode;
typedef enum {
	PT_PCM,
	PT_G711A,
	PT_G711U,
	PT_G726,
	PT_AEC,
	PT_ADPCM,
	PT_MAX,
} IMPAudioPalyloadType;
typedef enum {
	ADEC_MODE_PACK,
	ADEC_MODE_STREAM,
} IMPAudioDecMode;
typedef struct {
	IMPAudioSampleRate samplerate;
	IMPAudioBitWidth bitwidth;
	IMPAudioSoundMode soundmode;
	int frmNum;
	int numPerFrm;
	int chnCnt;
} IMPAudioIOAttr;
typedef struct {
	IMPAudioBitWidth bitwidth;
	IMPAudioSoundMode soundmode;
	uint32_t *virAddr;
	uint32_t phyAddr;
	int64_t timeStamp;
	int seq;
	int len;
} IMPAudioFrame;
/* T40: different (12 bytes there) */
typedef struct {
	int usrFrmDepth;
	int Rev;
} IMPAudioIChnParam;
typedef struct {
	int chnTotalNum;
	int chnFreeNum;
	int chnBusyNum;
} IMPAudioOChnState;
typedef struct {
	uint8_t *stream;
	uint32_t phyAddr;
	int len;
	int64_t timeStamp;
	int seq;
} IMPAudioStream;
typedef struct {
	IMPAudioPalyloadType type;
	int bufSize;
	uint32_t *value;
} IMPAudioEncChnAttr;
typedef struct {
	IMPAudioPalyloadType type;
	int maxFrmLen;
	char name[16];
	int (*openEncoder)(void *, void *);
	int (*encoderFrm)(void *, IMPAudioFrame *, unsigned char *, int *);
	int (*closeEncoder)(void *);
} IMPAudioEncEncoder;
typedef struct {
	IMPAudioPalyloadType type;
	int bufSize;
	IMPAudioDecMode mode;
	void *value;
} IMPAudioDecChnAttr;
typedef struct {
	IMPAudioPalyloadType type;
	char name[16];
	int (*openDecoder)(void *, void *);
	int (*decodeFrm)(void *, unsigned char *, int, unsigned short *, int *, int *);
	int (*getFrmInfo)(void *, void *);
	int (*closeDecoder)(void *);
} IMPAudioDecDecoder;
typedef struct {
	int TargetLevelDbfs;
	int CompressionGaindB;
} IMPAudioAgcConfig;
enum Level_ns {
	NS_LOW,
	NS_MODERATE,
	NS_HIGH,
	NS_VERYHIGH,
};

/* ------------------------------ functions ------------------------------ */
int IMP_AI_Disable(int);
int IMP_AI_DisableChn(int, int);
int IMP_AI_Enable(int);
int IMP_AI_EnableChn(int, int);
int IMP_AI_GetFrame(int, int, IMPAudioFrame *, IMPBlock);
int IMP_AI_PollingFrame(int, int, unsigned int);
int IMP_AI_ReleaseFrame(int, int, IMPAudioFrame *);
int IMP_AI_SetChnParam(int, int, IMPAudioIChnParam *);
int IMP_AI_SetGain(int, int, int);
int IMP_AI_SetPubAttr(int, IMPAudioIOAttr *);
int IMP_AI_SetVol(int, int, int);
int IMP_AO_ClearChnBuf(int, int);
int IMP_AO_Disable(int);
int IMP_AO_DisableChn(int, int);
int IMP_AO_Enable(int);
int IMP_AO_EnableChn(int, int);
int IMP_AO_FlushChnBuf(int, int);
int IMP_AO_SendFrame(int, int, IMPAudioFrame *, IMPBlock);
int IMP_AO_SetGain(int, int, int);
int IMP_AO_SetPubAttr(int, IMPAudioIOAttr *);
int IMP_AO_SetVol(int, int, int);
int IMP_Encoder_CreateChn(int, const IMPEncoderChnAttr *);
int IMP_Encoder_CreateGroup(int);
int IMP_Encoder_DestroyChn(int);
int IMP_Encoder_GetFd(int);
int IMP_Encoder_GetStream(int, IMPEncoderStream *, bool);
int IMP_Encoder_PollingStream(int, uint32_t);
int IMP_Encoder_Query(int, IMPEncoderChnStat *);
int IMP_Encoder_RegisterChn(int, int);
int IMP_Encoder_ReleaseStream(int, IMPEncoderStream *);
int IMP_Encoder_RequestIDR(int);
int IMP_Encoder_SetChnBitRate(int, int, int);
int IMP_Encoder_SetDefaultParam(IMPEncoderChnAttr *, IMPEncoderProfile, IMPEncoderRcMode, uint16_t, uint16_t, uint32_t, uint32_t, uint32_t, int, int, uint32_t);
int IMP_Encoder_StartRecvPic(int);
int IMP_Encoder_StopRecvPic(int);
int IMP_Encoder_UnRegisterChn(int);
int IMP_FrameSource_CreateChn(int, IMPFSChnAttr *);
int IMP_FrameSource_DestroyChn(int);
int IMP_FrameSource_DisableChn(int);
int IMP_FrameSource_EnableChn(int);
int IMP_FrameSource_GetFrame(int, IMPFrameInfo **);
int IMP_FrameSource_ReleaseFrame(int, IMPFrameInfo *);
int IMP_FrameSource_SetChnAttr(int, const IMPFSChnAttr *);
/* IMP_FrameSource_SetChnRotate: not in this SDK's headers, see imp_t31_116.h */
int IMP_FrameSource_SetFrameDepth(int, int);
int IMP_ISP_AddSensor(IMPSensorInfo *);
int IMP_ISP_Close(void);
int IMP_ISP_DelSensor(IMPSensorInfo *);
int IMP_ISP_DisableSensor(void);
int IMP_ISP_DisableTuning(void);
int IMP_ISP_EnableSensor(void);
int IMP_ISP_EnableTuning(void);
int IMP_ISP_Open(void);
int IMP_ISP_Tuning_DisableMovestate(void);
int IMP_ISP_Tuning_EnableMovestate(void);
int IMP_ISP_Tuning_GetAFMetrices(unsigned int *);
int IMP_ISP_Tuning_GetAeLuma(int *);
int IMP_ISP_Tuning_GetBlcAttr(IMPISPBlcAttr *);
int IMP_ISP_Tuning_GetEVAttr(IMPISPEVAttr *);
int IMP_ISP_Tuning_GetExpr(IMPISPExpr *);
int IMP_ISP_Tuning_GetGamma(IMPISPGamma *);
int IMP_ISP_Tuning_GetISPRunningMode(IMPISPRunningMode *);
int IMP_ISP_Tuning_GetMaxAgain(uint32_t *);
int IMP_ISP_Tuning_GetMaxDgain(uint32_t *);
int IMP_ISP_Tuning_GetSensorFPS(uint32_t *, uint32_t *);
int IMP_ISP_Tuning_GetTotalGain(uint32_t *);
int IMP_ISP_Tuning_GetWB(IMPISPWB *);
int IMP_ISP_Tuning_GetWB_Statis(IMPISPWB *);
int IMP_ISP_Tuning_SetAntiFlickerAttr(IMPISPAntiflickerAttr);
int IMP_ISP_Tuning_SetBcshHue(unsigned char);
int IMP_ISP_Tuning_SetBrightness(unsigned char);
int IMP_ISP_Tuning_SetContrast(unsigned char);
int IMP_ISP_Tuning_SetDRC_Strength(unsigned int);
int IMP_ISP_Tuning_SetExpr(IMPISPExpr *);
int IMP_ISP_Tuning_SetGamma(IMPISPGamma *);
int IMP_ISP_Tuning_SetISPHflip(IMPISPTuningOpsMode);
int IMP_ISP_Tuning_SetISPRunningMode(IMPISPRunningMode);
int IMP_ISP_Tuning_SetISPVflip(IMPISPTuningOpsMode);
int IMP_ISP_Tuning_SetMaxAgain(uint32_t);
int IMP_ISP_Tuning_SetMaxDgain(uint32_t);
int IMP_ISP_Tuning_SetSaturation(unsigned char);
int IMP_ISP_Tuning_SetSensorFPS(uint32_t, uint32_t);
int IMP_ISP_Tuning_SetSharpness(unsigned char);
int IMP_ISP_Tuning_SetSinterStrength(uint32_t);
int IMP_ISP_Tuning_SetTemperStrength(uint32_t);
int IMP_ISP_Tuning_SetWB(IMPISPWB *);
int IMP_ISP_WDR_ENABLE(IMPISPTuningOpsMode);
int IMP_IVS_CreateChn(int, IMPIVSInterface *);
int IMP_IVS_CreateGroup(int);
IMPIVSInterface *IMP_IVS_CreateMoveInterface(IMP_IVS_MoveParam *);
int IMP_IVS_DestroyChn(int);
int IMP_IVS_DestroyGroup(int);
void IMP_IVS_DestroyMoveInterface(IMPIVSInterface *);
int IMP_IVS_GetResult(int, void **);
int IMP_IVS_PollingResult(int, int);
int IMP_IVS_RegisterChn(int, int);
int IMP_IVS_ReleaseResult(int, void *);
int IMP_IVS_StartRecvPic(int);
int IMP_IVS_StopRecvPic(int);
int IMP_IVS_UnRegisterChn(int);
int IMP_OSD_CreateGroup(int);
IMPRgnHandle IMP_OSD_CreateRgn(IMPOSDRgnAttr *);
int IMP_OSD_DestroyGroup(int);
void IMP_OSD_DestroyRgn(IMPRgnHandle);
int IMP_OSD_GetGrpRgnAttr(IMPRgnHandle, int, IMPOSDGrpRgnAttr *);
int IMP_OSD_RegisterRgn(IMPRgnHandle, int, IMPOSDGrpRgnAttr *);
int IMP_OSD_SetGrpRgnAttr(IMPRgnHandle, int, IMPOSDGrpRgnAttr *);
/* IMP_OSD_SetPoolSize: not in this SDK's headers, see imp_t31_116.h */
int IMP_OSD_SetRgnAttr(IMPRgnHandle, IMPOSDRgnAttr *);
int IMP_OSD_ShowRgn(IMPRgnHandle, int, int);
int IMP_OSD_Start(int);
int IMP_OSD_Stop(int);
int IMP_OSD_UnRegisterRgn(IMPRgnHandle, int);
int IMP_OSD_UpdateRgnAttrData(IMPRgnHandle, IMPOSDRgnAttrData *);
int IMP_System_Bind(IMPCell *, IMPCell *);
int IMP_System_Exit(void);
const char *IMP_System_GetCPUInfo(void);
int IMP_System_Init(void);
int IMP_System_UnBind(IMPCell *, IMPCell *);

#endif
