/*
 * Encoder scheduler, T31, T40 and T41: channels, their lists and buffers, and the scheduler that shares the cores among them.
 *
 * One request goes through a channel per picture:
 *   chan_put_frame -> chan_prepare, chan_encode (chan_start.c) -> interrupt, chan_end_encoding (chan_end.c)
 *   -> chan_next_output -> callback
 * The hardware of the T31 has one core for video and one for JPEG, so a channel has one picture under way.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef SCHED_H
#define SCHED_H
#include <assert.h>
#include <string.h>
#include "enc_rc_types.h"
#include "enc_request.h"
#include "avpu_core.h"

void AL_RateCtrl_Deinit(AL_TRateCtrl *rc);
void AL_GopMngr_Deinit(AL_TGopMngr *g);

#define SCHED_API __attribute__((visibility("default")))
#if ENC_T41
/* what a core can do: encfront */
typedef struct {
	int32_t iMinWidth, iMaxWidth;
	int32_t iLcuSize;
	int32_t iResources;		/* blocks of 32x32 per second */
	int32_t iCycles32x32[4];
	bool bEnabled;
} AL_CoreConstraint;
ENC_SIZE(AL_CoreConstraint, 0x24);
void AL_CoreConstraintEnc_Init(AL_CoreConstraint *, int frequency, uint32_t codec);
int AL_CoreConstraintEnc_GetExpectedNumberOfCores(const AL_CoreConstraint *, const AL_TEncChanParam *);
int AL_CoreConstraintEnc_GetResources(const AL_CoreConstraint *, uint32_t options, int width, int height, int chroma,
				      uint16_t frame_rate, uint16_t clk_ratio, uint8_t cores);
#endif

#pragma GCC visibility push(hidden)

/* places in the channel that other parts read */
#if ENC_T40
#define CH_STREAMS	0x2a60
#define CH_SKIP		0x3d80
#define CH_BS		0x13174
#define CH_SHARED	0x13234
#elif ENC_T41
#define CH_STREAMS	0x5800
#define CH_SKIP		0x8078
#define CH_BS		0x17aa4
#define CH_SHARED	0x17ad8
#else
#define CH_STREAMS	0x2a50
#define CH_SKIP		0x3d70
#define CH_BS		0x12f94
#define CH_SHARED	0x12fd4
#endif

/* before T41 the GOP manager has to be told the codec each time */
#if ENC_T41
#define GOP_CODEC(codec)
#else
#define GOP_CODEC(codec) , codec
#endif

/* T40: the core also takes the columns of the search memory; the library always asks for them */
#if ENC_T40
#define CORE_KIND	, 2
#else
#define CORE_KIND
#endif

#define CH_SKIP_SIZE	(ENC_T41 ? 0x178 : 0x70)	/* up to the next multiple of 8 */

enum {
	MAX_CHANNELS = 32,
	MAX_SOURCES = 38,
	MAX_STREAMS = 320,
	MAX_FINISHED = 4,
	NUM_CMD_LISTS = ENC_T41 ? 20 : 19,	/* used in turn, so the records of the last pictures stay readable */
	MAX_INTERM = 18,
	MAX_REC = 20,
	MAX_GMV = 17,
	MAX_SKIP_TILES = 22,
	NO_BUF = 0xff,
	NO_CHANNEL = 0xff,
};

/* ---- channel numbers in the order of their turns (lists.c) */
struct turn_list {
	uint8_t id[MAX_CHANNELS];
	int count;
};
void turn_add(struct turn_list *l, uint8_t id);
void turn_remove(struct turn_list *l, uint8_t id);

/* ---- decoded picture buffer (dpb.c) */
struct dpb_pic {
	int32_t poc, frame_num;
	AL_ESliceType type;
	bool ref, output;		/* used for reference; still to be shown */
	bool lt, keep;			/* long-term; kept for later pictures only */
	uint8_t buf;
};

struct dpb {
	struct dpb_pic pic[MAX_REC];
	struct dpb_pic *by_age[MAX_REC], *by_poc[MAX_REC];
	int used, max, max_refs, num_refs;
	uint32_t codec;
	int32_t mmco_frame_num;		/* AVC: picture to drop by command, -1 none */
	int32_t max_frame_num;
	void (*acquire)(void *user, uint8_t buf);
	void (*release)(void *user, uint8_t buf);
	void *user;
#if ENC_T41
	bool ring;			/* one buffer for all: see ref_mngr */
#endif
};
void dpb_init(struct dpb *d, uint32_t codec, int max, int max_refs, void (*acquire)(void *, uint8_t),
	      void (*release)(void *, uint8_t), void *user);
void dpb_flush(struct dpb *d);
void dpb_push(struct dpb *d, const AL_TPictureInfo *pic, uint8_t buf);
void dpb_avail_refs(const struct dpb *d, const AL_TPictureInfo *pic, struct avail_refs *out);
void dpb_update_hevc(struct dpb *d, const struct ref_pic_set *set);
int32_t dpb_check_mmco(struct dpb *d, const AL_TPictureInfo *pic, const struct ref_pic_set *set);
void dpb_ref_info(const struct dpb *d, const AL_TPictureInfo *pic, AL_TRefInfo *info, int32_t *pocs);
uint32_t dpb_ref_mode(const struct dpb *d, int32_t poc);
bool dpb_is_listed(const struct dpb *d, int32_t poc);
uint8_t dpb_find_buf(const struct dpb *d, int32_t poc);

/* ---- reconstructed pictures (refmngr.c) */
struct ref_mngr {
	AL_MUTEX mutex;
	struct dpb dpb;
	AL_PADDR phys[MAX_REC];
	AL_VADDR virt[MAX_REC];
	int refs[MAX_REC];
	int num;
	uint8_t free[MAX_REC];			/* ring */
	unsigned int first, num_free;
	AL_TDimension dim;
	uint32_t codec;
	int chroma, bitdepth;
	bool compressed;
	size_t rec_size, mv_size;
#if ENC_T41
	struct {
		AL_EPlaneId id;
		int32_t offset, pitch;
	} plane[6];
	int num_planes;
	/*
	 * AL_OPT_MMA: there is one buffer, a little larger than a picture. The core writes the new picture into the
	 * ring that its reference leaves behind it; vectors and maps have two places that change roles.
	 */
	bool ring;
	uint32_t ref_y, ref_c, rec_y, rec_c;	/* where the pictures start in the rings of luma and chroma */
	uint32_t pic_y, pic_c, ring_y, ring_c;	/* sizes of a picture and of the rings */
	uint32_t ref_mv, rec_mv, step_mv;
	uint32_t ref_map, rec_map, step_map;
#endif
};
bool ref_mngr_init(struct ref_mngr *m, const AL_TEncChanParam *p, int max_refs, int dpb_size);
void ref_mngr_deinit(struct ref_mngr *m);
bool ref_mngr_add(struct ref_mngr *m, AL_PADDR phys, AL_VADDR virt, size_t size);
uint8_t ref_mngr_get_new(struct ref_mngr *m);
void ref_mngr_acquire(struct ref_mngr *m, uint8_t id);
void ref_mngr_release(struct ref_mngr *m, uint8_t id);
#if ENC_T41
void ref_mngr_frame_addrs(struct ref_mngr *m, uint8_t id, bool rec, AL_TFrmBufAddrs *a);
void ref_mngr_next_place(struct ref_mngr *m);
#else
void ref_mngr_frame_addrs(struct ref_mngr *m, uint8_t id, AL_PADDR *y, AL_PADDR *uv);
AL_PADDR ref_mngr_map_addr(struct ref_mngr *m, uint8_t id);
#endif
AL_PADDR ref_mngr_mv_addr(struct ref_mngr *m, uint8_t id, bool rec, AL_VADDR *virt);
void ref_mngr_fill_rec(struct ref_mngr *m, uint8_t id, AL_TPicBufAddrs *a);
void ref_mngr_ref_info(struct ref_mngr *m, const AL_TPictureInfo *pic, AL_TRefInfo *info, int32_t *pocs);

/* ---- source pictures; the GOP manager may take them out of order (srcreorder.c) */
enum src_state { SRC_AHEAD, SRC_READY, SRC_USED };
struct src_entry {
	AL_TEncPicBufAddrs addrs;	/* all 0: end of stream */
	AL_TEncInfo info;
	AL_TEncRequestInfo cmd;
	int order;
	enum src_state state;
	bool busy;
};
struct src_queue {
	AL_MUTEX mutex;
	struct src_entry entry[MAX_SOURCES];
	int num_added, num_seen;	/* pushed; offered to the GOP manager */
};
bool src_init(struct src_queue *q);
void src_deinit(struct src_queue *q);
bool src_add(struct src_queue *q, const AL_TEncPicBufAddrs *a, const AL_TEncInfo *i, const AL_TEncRequestInfo *r);
int src_num_waiting(struct src_queue *q);
bool src_all_seen(struct src_queue *q);
bool src_eos_next(struct src_queue *q);
const AL_TEncRequestInfo *src_next(struct src_queue *q);
bool src_is_ready(struct src_queue *q, int order);
const struct src_entry *src_find(struct src_queue *q, int order);
void src_set_used(struct src_queue *q, int order, bool used);
void src_end(struct src_queue *q, int order);

/* ---- stream and intermediate buffers (bufpool.c) */
struct stream_buf {
	AL_PADDR phys;
	AL_VADDR virt;
	int32_t size, offset;
	uint64_t user;
	AL_VADDR mv_out;
};
struct stream_mngr {
	AL_MUTEX mutex;
	struct stream_buf buf[MAX_STREAMS];
	unsigned int first, count;
};
struct stream_mngr *stream_mngr_create(void);
void stream_mngr_destroy(struct stream_mngr *m);
bool stream_put(struct stream_mngr *m, const struct stream_buf *b);
bool stream_get(struct stream_mngr *m, struct stream_buf *b);

struct interm_buf {
	AL_PADDR phys;
	AL_VADDR virt;
};
struct interm_mngr {
	AL_MUTEX mutex;
	struct interm_buf buf[MAX_INTERM];
	struct interm_buf *free[MAX_INTERM];	/* ring */
	unsigned int num, first, num_free;
	size_t ep1_size, wpp_size, ep2_size;	/* parts of a buffer in this order */
};
bool interm_init(struct interm_mngr *m, const AL_TEncChanParam *p);
void interm_deinit(struct interm_mngr *m);
size_t interm_size(const struct interm_mngr *m);
bool interm_add(struct interm_mngr *m, AL_PADDR phys, AL_VADDR virt, const void *ep1);
struct interm_buf *interm_get(struct interm_mngr *m);
void interm_release(struct interm_mngr *m, struct interm_buf *b, bool to_front);

#if !ENC_T41
/* ---- global motion of the last pictures (chan_cmd.c) */
struct gmv_mngr {
	struct {
		int32_t src_order, poc;
		int16_t x, y;
	} entry[MAX_GMV];
	int next;
};
void gmv_init(struct gmv_mngr *g);
void gmv_set_poc(struct gmv_mngr *g, int src_order, int poc);
void gmv_get(const struct gmv_mngr *g, AL_ESliceType type, int src_order, int poc_a, int poc_b, int16_t gmv[2][2],
	     bool low_delay);
#endif

/* ---- channel */
enum req_state {
	REQ_NONE,
	REQ_CHOSEN,			/* picture and references known, buffers missing */
	REQ_READY,
	REQ_RUNNING,
	REQ_ENDING,
};

struct finished {
	bool eos;
	AL_TEncPicStatus status;
	uint64_t stream_user;
};

struct dma_buf {
	AL_HANDLE handle;
	AL_VADDR virt;			/* aligned */
	AL_PADDR phys;
};

struct channel_cb {
	void (*end)(void *user, AL_TEncPicStatus *status, uint64_t stream_user);
	void *end_user;
	void (*core_done)(void *sched, uint8_t core);
	void *sched;
};

/*
 * Fixed places are those the slice code (AL_TEncChanSliceView) and the glue below IMP_Encoder read:
 * parameters, own and shared stream list, skipped picture, bit writer, number of the PPS.
 */
struct channel {
	AL_TEncChanParam p;				/* 00000 */
	union {
		struct {
			struct src_queue src;
		};
		uint8_t room0[CH_STREAMS - ((sizeof(AL_TEncChanParam) + 7) & ~7)];
	};
	struct stream_mngr *streams;
	union {
		struct {
			struct ref_mngr ref;
#if !ENC_T41
			struct gmv_mngr gmv;
#endif
			struct interm_mngr interm;
		};
		uint8_t room1[CH_SKIP - CH_STREAMS - (ENC_T41 ? 8 : 4)];
	};
	AL_TSkippedPicture skip;
#if !ENC_T41
	uint32_t skip_tiles[MAX_SKIP_TILES];
#endif
	union {
		struct {
			uint8_t id;
			uint8_t core0;			/* number of the core, and the core */
			AL_TEncCore *core;
			AL_MUTEX mutex;
			struct channel_cb cb;
			void (*destroyed)(void *user);
			void *destroyed_user;
			AL_TAllocator *dma;
			const void *ep1;		/* tables of the front end or NULL */
			uint32_t resources;

			AL_TGopMngrCtx gop;
			AL_TRateCtrl_Ctx rc;
			struct hwrc_param hw_rc_param[2];	/* I, P */
			struct dma_buf ep3[3];		/* tables of the hardware rate control by slice type */
			uint32_t ep3_state;		/* word the core left there, goes on to the next picture */
			bool scene_change;

			struct dma_buf cmds, srd;
			int next_cmds;
			int num_pending;		/* pictures, and the end of the stream, not yet begun */
			enum req_state state;
			AL_TEncRequest req;		/* the picture under way */
			struct finished finished[MAX_FINISHED];	/* ring */
			unsigned int finished_first, num_finished;
			int num_started, num_ended;
			int num_coded;			/* 0: the hardware loads all its tables */
			bool eos, eos_sent;		/* seen in the sources; told to the user */
			bool dying;
			bool first_pic;
			uint8_t idr_pic_id;
			uint16_t me_limit[2][2];	/* [B, P][horizontal, vertical] */
#if ENC_T41
			uint32_t template[1024];	/* record with all that the channel parameters decide */
			uint32_t last_cplx;		/* complexity of the last picture */
			int16_t last_qp;
#else
			int8_t beta_offset, tc_offset;	/* from the next IDR on */
			uint32_t trace_num;
#endif
		};
		uint8_t room2[CH_BS - 4 - CH_SKIP - CH_SKIP_SIZE];
	};
	uint32_t pad;
	AL_TBitStreamLite *bs;
#if ENC_T41
	bool pps_id_zero;
	uint8_t room3[CH_SHARED - CH_BS - 9];
	int8_t beta_offset, tc_offset;			/* of the last IDR, as the PPS has them */
#else
	uint8_t pps_id;
	union {
		uint8_t room3[CH_SHARED - CH_BS - 8];
		void *align3;
	};
#endif
	struct stream_mngr *shared_streams;		/* of the video channel a JPEG channel shares */
};
ENC_OFF(struct channel, streams, CH_STREAMS);
ENC_OFF(struct channel, skip, CH_SKIP);
ENC_OFF(struct channel, bs, CH_BS);
#if ENC_T41
ENC_OFF(struct channel, pps_id_zero, CH_BS + 4);
ENC_OFF(struct channel, beta_offset, CH_SHARED - 4);
#else
ENC_OFF(struct channel, pps_id, CH_BS + 4);
#endif
ENC_OFF(struct channel, shared_streams, CH_SHARED);
ENC_SIZE(struct channel, ENC_T41 ? CH_SHARED + 8 : CH_SHARED + 4);

static inline bool is_jpeg(const struct channel *ch)
{
	return AL_IS_JPEG(ch->p.eProfile);
}
static inline bool is_avc(const struct channel *ch)
{
	return AL_IS_AVC(ch->p.eProfile);
}
static inline bool hw_rc_on(const struct channel *ch)
{
	const AL_TRCParam *rc = &ch->p.tRCParam;

	/* The tables exist only if it was on at creation: the original used them without a look. */
	return ch->ep3[0].handle && (rc->eRCMode == AL_RC_LOW_LATENCY || rc->pMaxPictureSize[0] ||
				     rc->pMaxPictureSize[1] || rc->pMaxPictureSize[2]);
}
static inline int size_in_lcu(int size, int log2_lcu)
{
	return (size + (1 << log2_lcu) - 1) >> log2_lcu;
}
static inline int lcu_width(const AL_TEncChanParam *p)
{
	return size_in_lcu(p->uEncWidth, p->uMaxCuSize);
}
static inline int lcu_height(const AL_TEncChanParam *p)
{
	return size_in_lcu(p->uEncHeight, p->uMaxCuSize);
}
static inline const AL_TEncChanSliceView *slice_view(const struct channel *ch)
{
	return (const void *)ch;
}

struct channel_buffers {
	int num_rec, num_interm;
	size_t rec_size, interm_size;
};

/* channel.c */
AL_ERR chan_check_param(AL_TEncChanParam *p);
bool chan_init(struct channel *ch, AL_TEncChanParam *p, AL_TEncCore *core, uint8_t core0, uint8_t id,
	       uint32_t resources, AL_TAllocator *a, AL_TAllocator *dma, const struct channel_cb *cb,
	       const void *ep1);
void chan_deinit(struct channel *ch);
void chan_buffers(const struct channel *ch, struct channel_buffers *out);
bool chan_put_stream(struct channel *ch, AL_PADDR phys, AL_VADDR virt, int size, int offset, uint64_t user,
		     AL_VADDR mv_out);
bool chan_put_frame(struct channel *ch, const AL_TEncInfo *info, const AL_TEncRequestInfo *cmd,
		    const AL_TEncPicBufAddrs *addrs);
void chan_schedule_destroy(struct channel *ch, void (*done)(void *), void *user);
bool chan_next_output(struct channel *ch, struct finished *f);
void chan_hw_rc_tables(struct channel *ch, const AL_TRCParam *rc, const AL_TGopParam *gop, int type);

/* chan_cmd.c */
void chan_apply_params(struct channel *ch, const AL_TEncRequestInfo *cmd);
void chan_apply_gop(struct channel *ch, const AL_TEncRequestInfo *cmd, int num_waiting);
void chan_apply_pict(struct channel *ch, const AL_TEncRequestInfo *cmd, AL_TPictureInfo *pic);

/* chan_start.c. chan_prepare: false: no picture, or a buffer is missing */
bool chan_prepare(struct channel *ch);
void chan_encode(struct channel *ch);
void chan_set_source(struct channel *ch, AL_TEncRequest *req);
void chan_set_references(struct channel *ch, AL_TEncRequest *req);
void chan_set_ref_buffers(struct channel *ch, AL_TEncRequest *req, uint8_t rec);

/* slice.c, T41 slice41.c: slice parameters and records for the core */
void chan_fill_slice(struct channel *ch, AL_TEncRequest *req);
void chan_fill_picture(struct channel *ch, AL_TEncRequest *req);
void chan_write_records(struct channel *ch, AL_TEncRequest *req);
void chan_fill_hw_rc(struct channel *ch, AL_TEncRequest *req, int slice);
void chan_jpeg_regs(struct channel *ch, AL_TEncRequest *req);

/* chan_end.c: false: nothing ended */
bool chan_end_encoding(struct channel *ch);
int copy_escaped(uint8_t *out, const uint8_t *in, int size);
void chan_release_refs(struct channel *ch, AL_TEncRequest *req);

/* lda.c */
void fill_lambdas(uint32_t mode, const uint8_t *loaded, AL_ESliceType type, uint8_t temp_id,
		  const AL_TEncChanParam *p, uint8_t *ep1, bool golden);
#if ENC_T41
/* cplx: of the picture before, all LCUs; preset: no such picture */
void fill_auto_qp(uint8_t *ep2, uint8_t min_qp, uint8_t max_qp, bool preset, int cplx, int num_lcu, int log2_lcu,
		  int qp);
#else
void fill_auto_qp(uint8_t *ep2, uint8_t min_qp, uint8_t max_qp, bool preset);
#endif

/* chan_util.c */
void hook_frame_start(const struct channel *ch, const AL_TEncRequest *req);
struct enc_frame;
struct enc_frame *hook_frame(uint64_t src_handle);
#if ENC_T31
void hook_jpeg_end(struct enc_frame *f, const AL_TEncSliceStatus *st, int quality);
void hook_video_end(struct enc_frame *f, const AL_TEncSliceStatus *st);
#else
void hook_core_end(struct enc_frame *f);
#endif
#if ENC_T41
int hook_jpeg_quality(uint64_t src_handle);	/* 0: that of the rate control */
#endif

/* buffers of the channel for the hardware, aligned to 32 bytes and cleared */
bool dma_buf_alloc(struct dma_buf *b, AL_TAllocator *dma, const char *name, size_t size);
void dma_buf_free(struct dma_buf *b, AL_TAllocator *dma);

/* ---- scheduler (scheduler.c) */
enum { MAX_CORES = 2, NUM_MODULES = 2 };	/* one for video, then the one for JPEG */

struct core_state {
	uint8_t channel[NUM_MODULES];	/* that runs there */
	bool running[NUM_MODULES];
	bool clock[NUM_MODULES];
	int free_resources, max_width;
};

struct scheduler {
	uint8_t reserved[4];		/* the channel handles below are found by their numbers only */
	struct channel *channel[MAX_CHANNELS];
	int num_cores;			/* video */
	uint32_t frequency;
	AL_TIpCtrl *ip;
	AL_TAllocator *alloc, *dma;
	AL_TEncCore core[MAX_CORES];
	struct core_state state[MAX_CORES];
	struct turn_list free_ids, active;
	AL_TBitStreamLite bs;
	uint8_t bs_buf[0x200];
	bool busy, again;		/* one thread works, others tell it to look again */
	AL_MUTEX mutex, core_mutex;
};
bool scheduler_init(struct scheduler *s, AL_TAllocator *a, AL_TAllocator *dma, AL_TIpCtrl *ip, int num_cores,
		    uint32_t frequency);
void scheduler_deinit(struct scheduler *s);
int scheduler_create_channel(struct scheduler *s, AL_TEncChanParam *p, const void *ep1, const struct channel_cb *cb,
			     AL_TAllocator *dma, AL_ERR *err);
void scheduler_destroy_channel(struct scheduler *s, uint8_t id, void (*done)(void *), void *user);
void scheduler_put_stream(struct scheduler *s, uint8_t id, AL_PADDR phys, AL_VADDR virt, int size, int offset,
			  uint64_t user, AL_VADDR mv_out);
bool scheduler_encode(struct scheduler *s, uint8_t id, const AL_TEncInfo *info, const AL_TEncRequestInfo *cmd,
		      const AL_TEncPicBufAddrs *addrs);

/* for the glue: h is what AL_SchedulerCpu_Create returned, plus 4 */
SCHED_API struct channel *GetChMngrCtx(void *h, uint8_t id);
#pragma GCC visibility pop
#endif
