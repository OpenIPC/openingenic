/*
 * What avpu/api uses of the encoder library: exported AL_* and Rtos_* functions and the parts of
 * their structures that cross the boundary.  Offsets are those of libimp.so 1.1.6 for T31; T40 (1.2.0) has one more field
 * in the settings, and all behind it 4 bytes later.  T41 (1.2.0) has settings of its own.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_AL_H
#define ENC_AL_H
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>

#ifndef AT
#define AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)
#endif

#ifdef CHIP_T40
#define AL_T40 4
#else
#define AL_T40 0
#endif

#ifdef CHIP_T41
#define AL_T41 1
#else
#define AL_T41 0
#endif

#define AL_FOREVER 0xffffffffu
#define AL_ERROR 0x80		/* codes from here on are errors, below are warnings */

/* --------------------------------------------------------------- operating system */
void *Rtos_Malloc(size_t);
void Rtos_Free(void *);
uint64_t Rtos_GetTime(void);	/* us, monotonic */
void *Rtos_CreateMutex(void);
void Rtos_DeleteMutex(void *);
int Rtos_GetMutex(void *);
int Rtos_ReleaseMutex(void *);
void *Rtos_CreateSemaphore(int count);
void Rtos_DeleteSemaphore(void *);
int Rtos_GetSemaphore(void *, uint32_t wait);
int Rtos_ReleaseSemaphore(void *);
void *Rtos_CreateEvent(int state);
void Rtos_DeleteEvent(void *);
int Rtos_WaitEvent(void *, uint32_t wait);
int Rtos_SetEvent(void *);

/* --------------------------------------------------------------- memory */
struct al_allocator { const struct al_allocator_ops *ops; };
#ifdef CHIP_T41
typedef uint64_t al_paddr;
#else
typedef uint32_t al_paddr;
#endif
struct al_allocator_ops {
	int (*destroy)(struct al_allocator *);
	void *(*alloc)(struct al_allocator *, size_t);
	int (*free)(struct al_allocator *, void *);
	void *(*get_vaddr)(struct al_allocator *, void *);	/* 0c */
	uint32_t (*get_paddr)(struct al_allocator *, void *);
	void *(*alloc_named)(struct al_allocator *, size_t, const char *);
#ifdef CHIP_T41
	void *sync[2];
#endif
	/* buffers around memory of someone else; absent in some allocators */
	void *(*ext_alloc)(struct al_allocator *, size_t);	/* 18; T41 20 */
	int (*ext_free)(struct al_allocator *, void *);
	void (*ext_set)(struct al_allocator *, void *buf, uint32_t vaddr, al_paddr paddr, uint32_t size);	/* 20; T41 28 */
};
AT(struct al_allocator_ops, get_vaddr, 0xc); AT(struct al_allocator_ops, ext_set, AL_T41 ? 0x28 : 0x20);

/* --------------------------------------------------------------- buffers */
struct al_meta { int type; int (*destroy)(struct al_meta *); struct al_meta *(*clone)(struct al_meta *); };
enum { AL_META_STREAM = 1, AL_META_PICTURE = 3 };

struct al_section { uint32_t offset, length, flags; uint32_t nal; uint32_t slice; };
#define AL_SECTION_END (1u << 29)
struct al_stream_meta {
	struct al_meta meta;
	uint8_t r0c[4];
	struct al_section *section;	/* 10 */
	uint16_t nr, max;		/* 14 */
};
SIZE(struct al_section, 0x14); AT(struct al_stream_meta, section, 0x10); AT(struct al_stream_meta, nr, 0x14);

enum { AL_CHUNKS = AL_T41 ? 6 : 3 };
struct al_buffer {
	struct al_allocator *allocator;
	uint32_t r04;
	uint32_t size[AL_CHUNKS];	/* 08 */
	void *handle[AL_CHUNKS];	/* 14; T41 20 */
	uint8_t ext, r21[AL_CHUNKS - 1];	/* 20; 38 memory belongs to the frame, not to the pool */
	void *user;			/* 24; 40 the enc_frame a picture was made from */
};
AT(struct al_buffer, size, 8); AT(struct al_buffer, handle, AL_T41 ? 0x20 : 0x14); AT(struct al_buffer, ext, AL_T41 ? 0x38 : 0x20); AT(struct al_buffer, user, AL_T41 ? 0x40 : 0x24);

typedef void (*al_buffer_free)(struct al_buffer *);
struct al_buffer *AL_Buffer_Create_And_AllocateNamed(struct al_allocator *, size_t, int ext, uint32_t align, al_buffer_free, const char *name);
void AL_Buffer_Destroy(struct al_buffer *);
/* T41: in the memory of IMP_Encoder_SetAvpuBsShare(), which stays when the buffer goes */
struct imp_alloc;
struct al_buffer *AL_Buffer_Add_And_Named(struct al_allocator *, size_t, int ext, uint32_t align, al_buffer_free, const char *name, struct imp_alloc *);
void AL_sBuffer_Destroy(struct al_buffer *);
void AL_Buffer_Ref(struct al_buffer *);
void AL_Buffer_Unref(struct al_buffer *);
void AL_Buffer_SetUserData(struct al_buffer *, void *);
void *AL_Buffer_GetUserData(struct al_buffer *);
int AL_Buffer_AddMetaData(struct al_buffer *, struct al_meta *);
void *AL_Buffer_GetMetaData(struct al_buffer *, int type);
uint8_t *AL_Buffer_GetData(struct al_buffer *);
uint32_t AL_Buffer_GetSize(struct al_buffer *);
struct al_meta *AL_StreamMetaData_Create(uint16_t sections);
struct al_meta *AL_PictureMetaData_Create(void);

struct al_dim { int width, height; };
#ifdef CHIP_T41
struct al_plane { int id, offset, pitch; };
enum { AL_PLANE_UV = 3 };
#else
struct al_plane { int id, offset, pitch, size; };
enum { AL_PLANE_UV = 1 };
#endif
struct al_picfmt { int chroma, depth, storage, order, compressed; };	/* passed and returned by value */
struct al_buffer *AL_PixMapBuffer_Create(struct al_allocator *, al_buffer_free, struct al_dim, uint32_t fourcc);
int AL_PixMapBuffer_Allocate_And_AddPlanes(struct al_buffer *, size_t, int ext, uint32_t align, const struct al_plane *, int nr, const char *name);

/* --------------------------------------------------------------- sizes and formats */
int AL_GetBitDepth(uint32_t fourcc);
int AL_GetStorageMode(uint32_t fourcc);
int AL_GetChromaMode(uint32_t fourcc);
int AL_IsSemiPlanar(uint32_t fourcc);
int AL_IsCompressed(uint32_t fourcc);
int AL_GetSrcStorageMode(int mode);
int AL_IsSrcCompressed(int mode);
struct al_picfmt AL_EncGetSrcPicFormat(int chroma, uint8_t depth, int storage, int compressed);
uint32_t AL_GetFourCC(struct al_picfmt);
int AL_EncGetMinPitch(int width, uint8_t depth, int storage);
int AL_GetAllocSizeSrc_Y(int mode, int pitch, int height);
int AL_GetAllocSizeSrc_UV(int mode, int pitch, int height, int chroma);
int AL_GetAllocSizeSrc_MapY(int width, int height, int mode);
int AL_GetAllocSizeSrc_MapUV(int width, int height, int mode, int chroma);
#ifdef CHIP_T40
#define GetFbcMapPitch AL_GetFbcMapPitch
#endif
int GetFbcMapPitch(int width, int storage);
#ifdef CHIP_T41
uint32_t AL_GetAllocSizeEP2(int width, int height, int codec, uint8_t log2_ctb);
#else
uint32_t AL_GetAllocSizeEP2(int width, int height, int codec);
#endif
int AL_GetMitigatedMaxNalSize(int width, int height, int chroma, int depth);
uint32_t GetPcmVclNalSize(int width, int height, int chroma, int depth);

/* --------------------------------------------------------------- encoder */
enum { AL_QPS = AL_T41 ? 3 : 1 };	/* limits of the QP: T41 for B, P, I pictures */
struct al_rc {				/* rate control */
	uint32_t mode;			/* 00 IMPEncoderRcMode */
	uint32_t initial_delay, cpb;	/* 04 08 in 1/90000 s */
	uint16_t fps, clk;		/* 0c frame rate = fps * 1000 / clk */
	uint32_t target, max;		/* 10 14 bit/s */
#ifdef CHIP_T41
	uint32_t max_skip;		/* 18 */
#endif
	int16_t init_qp, min_qp[AL_QPS], max_qp[AL_QPS];	/* 18 1a 1c; T41 1c 1e 24 */
	int16_t ip_delta, pb_delta;	/* 1e 20 */
	uint8_t lt_golden, r23;		/* 22 */
	uint16_t golden_delta, golden_freq;	/* 24 26 */
	uint32_t options;		/* 28 */
	uint32_t r2c;
#ifdef CHIP_T41
	uint16_t min_psnr;
#endif
	uint16_t max_psnr, r32;		/* 30; T41 3e in 1/100 dB */
	uint32_t max_size[3];		/* 34; 44 bits of a B, P, I picture */
};
#ifdef CHIP_T41
SIZE(struct al_rc, 0x50); AT(struct al_rc, init_qp, 0x1c); AT(struct al_rc, max_qp, 0x24); AT(struct al_rc, lt_golden, 0x2e); AT(struct al_rc, max_psnr, 0x3e); AT(struct al_rc, max_size, 0x44);
#else
SIZE(struct al_rc, 0x40); AT(struct al_rc, target, 0x10); AT(struct al_rc, lt_golden, 0x22); AT(struct al_rc, max_psnr, 0x30); AT(struct al_rc, max_size, 0x34);
#endif

struct al_gop {
	uint32_t mode;			/* 00 2 default, 4 pyramidal */
	uint16_t length;		/* 04 */
	uint8_t nr_b, golden;		/* 06 */
	uint32_t idr_freq;		/* 08 */
#ifdef CHIP_T41
	uint8_t lt, r0d, ltrc, r0f;	/* 0c */
	uint32_t lt_freq;		/* 10 */
	uint32_t gdr;			/* 14 */
	uint32_t gdr_freq;
#else
	uint8_t lt, ltrc, r0e[2];	/* 0c */
	uint32_t lt_freq;		/* 10 */
	uint32_t gdr;			/* 14 */
#endif
	uint32_t r18;
};
SIZE(struct al_gop, AL_T41 ? 0x20 : 0x1c); AT(struct al_gop, lt_freq, 0x10);

#ifdef CHIP_T41
struct al_settings {			/* the first layer's channel comes first */
	uint32_t r00;
	uint16_t width, height;		/* 004 */
	uint16_t src_width, src_height;	/* 008 */
	uint32_t r0c;
	uint32_t pic_format;		/* 010 depth luma 0-3, chroma 4-7, chroma mode 8-11 */
	uint32_t full_range;
	uint32_t src_mode;		/* 018 */
	uint8_t depth, r1d[3];		/* 01c */
	uint32_t profile;		/* 020 IMPEncoderProfile */
	uint8_t level, tier, r26[2];	/* 024 */
	uint32_t r28[3];
	uint32_t options, tools;	/* 034 038 */
	uint8_t r3c[2];
	int8_t cb_slice_qp, cr_slice_qp, cb_pic_qp, cr_pic_qp;	/* 03e */
	uint8_t r42[3], cabac_idc, r46[2];
	uint16_t slice_size, slices;	/* 048 04a */
	uint8_t r4c[0x10];
	uint8_t cu_max, cu_min, tu_max, tu_min;	/* 05c log2 */
	uint8_t r60[4];
	uint32_t entropy;		/* 064 0 CAVLC, 1 CABAC */
	uint8_t r68[6];
	uint16_t jpeg_density[2];	/* 06e */
	uint8_t r72[0x82];
	struct al_rc rc;		/* 0f4 */
	struct al_gop gop;		/* 144 */
	uint8_t r164, subframe, r166[2];	/* 164 */
	uint32_t lda, r16c[6];		/* 168 */
	uint16_t mv_range;		/* 184 lines a vector may go down or up */
	uint8_t r186[0x12];
	uint32_t colour, transfer, matrix, aspect_ratio;	/* 198 as in the stream; aspect ratio 4: none */
	uint32_t scaling_list;		/* 1a8 */
	uint8_t r1ac[8];
	uint32_t qp_ctrl, qp_table;	/* 1b4 1b8 */
	uint32_t r1bc;
	int nr_layers;			/* 1c0 */
	uint8_t r1c4[0x7d0];
};
enum { AL_LAYER_SIZE = 0x18c };
SIZE(struct al_settings, 0x994); AT(struct al_settings, profile, 0x20); AT(struct al_settings, options, 0x34); AT(struct al_settings, cb_slice_qp, 0x3e);
AT(struct al_settings, slices, 0x4a); AT(struct al_settings, cu_max, 0x5c); AT(struct al_settings, entropy, 0x64); AT(struct al_settings, rc, 0xf4);
AT(struct al_settings, gop, 0x144); AT(struct al_settings, subframe, 0x165); AT(struct al_settings, mv_range, 0x184); AT(struct al_settings, colour, 0x198); AT(struct al_settings, qp_ctrl, 0x1b4);
AT(struct al_settings, nr_layers, 0x1c0);
#else
struct al_settings {			/* the first layer's channel comes first */
	uint16_t r00[2];
	uint16_t width, height;		/* 04 */
	uint16_t src_width, src_height;	/* 08 */
	uint32_t r0c;
	uint32_t pic_format;		/* 10 depth luma 0-3, chroma 4-7, chroma mode 8-11 */
	uint32_t src_mode;		/* 14 */
	uint8_t depth, r19[3];		/* 18 */
	uint32_t profile;		/* 1c IMPEncoderProfile */
	uint8_t level, tier, r22[2];	/* 20 */
	uint32_t r24, r28;
	uint32_t options, tools;	/* 2c 30 */
	uint8_t r34[2];
	int8_t cb_slice_qp, cr_slice_qp, cb_pic_qp, cr_pic_qp;	/* 36 */
	uint8_t r3a, cabac_idc, r3c[4];
	uint16_t slices;		/* 40 */
	uint8_t r42[0x12 + AL_T40];
	uint32_t entropy;		/* 54 0 CAVLC, 1 CABAC */
	uint8_t r58[0x10];
	struct al_rc rc;		/* 68 */
	struct al_gop gop;		/* a8 */
	uint8_t subframe, rc5[0x23];	/* c4 */
	uint32_t fisheye;		/* e8 */
	uint32_t rec[4];
	uint32_t aspect_ratio, colour, transfer, matrix;	/* fc as in the stream; aspect ratio 4: none */
	uint32_t scaling_list;		/* 10c */
	uint8_t r110[8];
	uint32_t qp_ctrl, qp_table;	/* 118 11c */
	uint32_t r120;
	int nr_layers;			/* 124 */
	uint8_t r128[0x62c];
#ifdef CHIP_T40
	uint32_t sei[4];		/* AL_Encode_SetSei() */
#endif
};
enum { AL_LAYER_SIZE = 0xf0 + AL_T40 };
SIZE(struct al_settings, AL_T40 ? 0x768 : 0x754); AT(struct al_settings, options, 0x2c); AT(struct al_settings, cb_slice_qp, 0x36); AT(struct al_settings, entropy, 0x54 + AL_T40);
AT(struct al_settings, rc, 0x68 + AL_T40); AT(struct al_settings, gop, 0xa8 + AL_T40); AT(struct al_settings, qp_ctrl, 0x118 + AL_T40); AT(struct al_settings, nr_layers, 0x124 + AL_T40);
#endif

void AL_Settings_SetDefaults(struct al_settings *);
void AL_Settings_SetDefaultParam(struct al_settings *);
int AL_Settings_CheckValidity(struct al_settings *, void *channel, FILE *);
int AL_Settings_CheckCoherency(struct al_settings *, void *channel, uint32_t fourcc, FILE *);
uint32_t AL_sSettings_GetMaxCPBSize(const struct al_settings *);

struct al_encoder { struct al_encoder_ctx *ctx; };
typedef void (*al_encoder_end)(void *user, struct al_buffer *stream, struct al_buffer *src);
unsigned AL_Encoder_Create(struct al_encoder **, void *scheduler, struct al_allocator *, struct al_settings *, al_encoder_end, void *user);
void AL_Encoder_Destroy(struct al_encoder *);
int AL_Encoder_Process(struct al_encoder *, struct al_buffer *src, struct al_buffer *qp);
int AL_Encoder_PutStreamBuffer(struct al_encoder *, struct al_buffer *);
unsigned AL_Encoder_GetLastError(struct al_encoder *);
const char *AL_Encoder_ErrorToString(unsigned);
void AL_Encoder_NotifyUseLongTerm(struct al_encoder *);
int AL_Encoder_RestartGop(struct al_encoder *);
int AL_Encoder_GetRcParam(struct al_encoder *, struct al_rc *);
int AL_Encoder_SetRcParam(struct al_encoder *, struct al_rc *);
int AL_Encoder_GetFrameRate(struct al_encoder *, uint16_t *fps, uint16_t *clk);
int AL_Encoder_SetFrameRate(struct al_encoder *, uint16_t fps, uint16_t clk);
int AL_Encoder_SetQP(struct al_encoder *, int16_t);
int AL_Encoder_SetQPBounds(struct al_encoder *, int16_t min, int16_t max);
int AL_Encoder_SetQPIPDelta(struct al_encoder *, int16_t);
int AL_Encoder_SetBitRate(struct al_encoder *, uint32_t target, uint32_t max);
int AL_Encoder_GetGopParam(struct al_encoder *, struct al_gop *);
int AL_Encoder_SetGopParam(struct al_encoder *, struct al_gop *);
int AL_Encoder_SetGopLength(struct al_encoder *, int length);
/* T41; type: 1 P, 2 I */
int AL_Encoder_SetFreqIDR(struct al_encoder *, int pictures);
int AL_Encoder_SetMaxBitRate(struct al_encoder *, uint32_t target, uint32_t max);
int AL_Encoder_SetQPBoundsPerFrameType(struct al_encoder *, int16_t min, int16_t max, int type);
int AL_Encoder_SetMaxPictureSizePerFrameType(struct al_encoder *, uint32_t bits, int type);
/* T40: text of the user in the stream.  The encoder keeps the two pointers. */
struct al_sei { uint8_t *uuid, *data; int size; uint8_t always; };
enum { AL_SEI_USER = 0x20 };
int AL_Encode_SetSei(struct al_encoder *, uint32_t flags, uint8_t *uuid, uint8_t *data, int size, int always);
int AL_Encode_GetSei(struct al_encoder *, uint32_t *flags, struct al_sei *);

/* --------------------------------------------------------------- hardware */
struct al_board;
struct al_board *AL_Board_Create(const char *dev, uint32_t irq_clear, uint32_t irq_mask, uint32_t irqs);
void AL_Board_Destroy(struct al_board *);
#ifdef CHIP_T41
#define ShowBoardInformation ShowBoardInfo
int AL_Lib_Encoder_Init(int arch);
void AL_Lib_Encoder_DeInit(void);
void *AL_HwTimerInit(void *timer, struct al_board *, int type);
#else
void *AL_HwTimerInit(void *timer, struct al_board *);
#endif
int ShowBoardInformation(struct al_board *);
struct al_allocator *AL_DmaAlloc_Create(const char *dev);
int AL_DmaAlloc_Destroy(struct al_allocator *);
struct al_allocator *AL_DmaAlloc_GetAllocator(int pool);
void *AL_SchedulerCpu_Create(struct al_board *, struct al_allocator *);
void AL_SchedulerCpu_Destroy(void *);
void *GetChMngrCtx(void *scheduler, uint8_t channel);
#endif
