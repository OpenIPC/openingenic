/*
 * Glue between the encoder channels and the encoder library: one codec per channel, each with a pool of
 * source pictures, a pool of stream buffers and a queue of finished ones.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdlib.h>
#include <string.h>
#include "enc_int.h"
#include "al.h"
#include "bufpool.h"
#include "codec.h"
#include "enc_frame.h"

enum { NR_CODECS = ENC_T40 ? 8 : 6, PROFILE_JPEG = 4 };
enum { RC_FIXQP, RC_CBR, RC_VBR, RC_SKIP, RC_CAPPED_VBR, RC_CAPPED_QUALITY = 8 };
enum { SLICE_P = 1, SLICE_I };
#define TYPE(set) ((set)->profile >> 24)

static struct {
	struct al_board *board;
	struct al_allocator *mem;
	void *scheduler, *lock;
	void *timer[3];
	struct codec *codec[NR_CODECS];
} g;

struct codec {
	struct codec_param par;
	struct al_encoder *enc;
	void *eos;			/* event: everything coded */
	struct al_pool_config stream_cfg;
	struct al_pool stream_pool;
	struct al_fifo streams, sources;	/* finished, in the same order */
	struct al_pix_config src_cfg;
	struct al_pool src_pool;
	uint32_t fourcc;
	int pic_type;			/* -1: not reported */
	uint8_t shared_mem;		/* T41: the stream buffer is that of IMP_Encoder_SetAvpuBsShare() */
};

static int shares_streams(const struct codec_param *p) { return TYPE(&p->set) == PROFILE_JPEG && p->share; }
static int has_bitrate(const struct al_rc *rc) { return rc->mode == RC_CBR || rc->mode == RC_VBR || rc->mode == RC_CAPPED_VBR || rc->mode == RC_CAPPED_QUALITY; }
static int clamp(int v, int min, int max) { return v < min ? min : v > max ? max : v; }

/* ---------------------------------------------------------------- checks */
static int check_gop(struct al_settings *s, struct al_gop *gop)
{
#ifdef CHIP_T41
	unsigned fps = s->rc.fps;
#else
	unsigned fps = s->rc.clk ? s->rc.fps * 1000 / s->rc.clk : 0;
#endif
	unsigned idr = gop->idr_freq, len;

	if (!fps)	/* below one frame per second the original divides by zero */
		fps = 1;
	if (idr > 1000 - fps)
		idr = 1000 - fps;
	idr = (idr + fps - 1) / fps * fps;
	len = gop->length < idr ? gop->length : idr;
	gop->idr_freq = idr;
	gop->length = (len + fps - 1) / fps * fps;

	if (gop->mode != 2 && gop->mode != 4 && gop->mode != 0x10) {
		fprintf(stderr, "invalid tGopParam.eMode(0x%x) to encode\n", gop->mode);
		return -1;
	}
	if (s->rc.mode == RC_SKIP || s->subframe)
		gop->nr_b = 0;
	else if (gop->mode == 2 && gop->nr_b > 4)
		gop->nr_b = 4;
	if (gop->mode == 4 && gop->nr_b != 3 && gop->nr_b != 5 && gop->nr_b != 7 && gop->nr_b != 15) {
		fprintf(stderr, "Warning: force uNumB(%u) to 3 to encode, we only support 3, 5, 7, 15 when tGopParam.eMode is PYRAMIDAL\n", gop->nr_b);
		gop->nr_b = 3;
	}
	if (TYPE(s) ? (s->profile & 0xff0200ff) == 0x1020004 : s->profile & 0x800) {
		if (gop->length > 1) {
			gop->length = 0;
			fprintf(stderr, "!! Gop.Length shall be set to 0 or 1 for Intra only profile; it will be adjusted!!\n");
		}
		if (gop->idr_freq > 1) {
			gop->idr_freq = 0;
			fprintf(stderr, "!! Gop.uFreqIDR shall be set to 0 or 1 for Intra only profile; it will be adjusted!!\n");
		}
	}
	if (!TYPE(s)) {
		if (gop->mode & 4 && (s->profile & 0xff) == IMP_ENC_PROFILE_AVC_BASELINE) {
			fprintf(stderr, "!! PYRAMIDAL GOP pattern doesn't allows baseline profile !!\n");
			return -1;
		}
		if ((s->profile & ~0x200) == IMP_ENC_PROFILE_AVC_BASELINE || s->profile == 0x3064)
			gop->nr_b = 0;
	}
	if (gop->mode == 2) {
		int b = gop->length > 2 ? gop->length - 2 : 0;

		if (b < gop->nr_b) {
			fprintf(stderr, "!! Warning : number of B frames per GOP is too high\n");
			gop->nr_b = b;
		}
	}
	if (gop->mode == 4) {
		int n = gop->nr_b + 1;

		if ((gop->length - 1) % n) {
			fprintf(stderr, "!! The specified Gop.Length value in pyramidal gop mode is not reachable, value will be adjusted !!\n");
			gop->length = (gop->length + n - 1) / n * n + 1;
		}
	}
	if (gop->lt_freq && !gop->lt) {
		fprintf(stderr, "!! Enabling long term references as a long term frequency is provided !!\n");
		gop->lt = 1;
	}
	if (gop->mode == 4 && gop->lt) {
		fprintf(stderr, "!! Long Term reference are not allowed with PYRAMIDAL GOP, it will be adjusted !!\n");
		gop->lt = 0;
		gop->lt_freq = 0;
	}
	if (gop->gdr == 2)
		s->tools |= 0x40;	/* constrained intra prediction */

	s->rc.lt_golden = 0;
	if (gop->mode != 2) {
		gop->ltrc = 0;
	} else if (!gop->nr_b && gop->length) {
		s->rc.lt_golden = gop->idr_freq / gop->length >= 2;
		s->rc.golden_delta = s->rc.lt_golden ? 3 : 0;
		s->rc.golden_freq = s->rc.lt_golden ? gop->length : 0;
	}
	gop->length = gop->idr_freq;
	return 0;
}

static int check_qp(int qp, const char *name, int pic, const char *slice_name, int slice)
{
	int sum = qp + pic + slice;

	if (sum >= 3 && sum <= 48)
		return 0;
	if (slice_name)
		fprintf(stderr, "pRCParam->iInitialQP(%d)+pChParam->%s(%d)+pChParam->%s(%d)=%d not in range [-3, 48]\n", qp, name, pic, slice_name, slice, sum);
	else
		fprintf(stderr, "pRCParam->iInitialQP(%d)+pChParam->%s(%d)=%d not in range [-3,48]\n", qp, name, pic, sum);
	return -1;
}

static int check_slice_qp(int qp, const char *name, int offset)
{
	if (qp + offset >= 0 && qp + offset <= 51)
		return 0;
	fprintf(stderr, "pRCParam->iInitialQP(%d) + pChParam->%s(%d) = %d not int range [0,51]\n", qp, name, offset, qp + offset);
	return -1;
}

static int check_rc(const struct al_settings *s, struct al_rc *rc, uint32_t fourcc)
{
	int type = TYPE(s), top = type == PROFILE_JPEG ? 100 : 51, i;

	if (rc->mode != RC_FIXQP && !has_bitrate(rc)) {
		fprintf(stderr, "invalid eRCMode(%d) to encode\n", rc->mode);
		return -1;
	}
	rc->init_qp = rc->init_qp < 0 ? -(rc->mode != RC_FIXQP) : clamp(rc->init_qp, 0, top);
	for (i = 0; i < AL_QPS; i++) {
		rc->max_qp[i] = clamp(rc->max_qp[i], 0, top);
		rc->min_qp[i] = clamp(rc->min_qp[i], 0, rc->max_qp[i]);
	}
	rc->ip_delta = clamp(rc->ip_delta, -1, top);
	rc->pb_delta = clamp(rc->pb_delta, -1, top);
	rc->max_psnr = clamp(rc->max_psnr, 3000, 5000);
	if (has_bitrate(rc)) {
		if (rc->target < 10)
			rc->target = 10;
		if (rc->max < rc->target)
			rc->max = rc->target;
	}
	rc->max_size[1] = rc->max_size[2] / 1.4;
	rc->max_size[0] = rc->max_size[1] / 1.3;

	if (type == 0 && rc->init_qp != -1 && !s->qp_ctrl && !s->qp_table
	    && (check_slice_qp(rc->init_qp, "iCrSliceQpOffset", s->cr_slice_qp) || check_slice_qp(rc->init_qp, "iCbSliceQpOffset", s->cb_slice_qp)))
		return -1;
	if (rc->mode == RC_CBR) {
		rc->max = rc->target;
	} else if (rc->max < rc->target) {
		fprintf(stderr, "!! Warning specified MaxBitRate has to be greater than or equal to [Target]BitRate and will be adjusted!!\n");
		rc->max = rc->target;
	}
	if (type == 0 || type == 1) {
		if (rc->mode == RC_CBR) {
			int luma = s->pic_format & 15, chroma = s->pic_format >> 4 & 15;
			uint64_t pcm = GetPcmVclNalSize(s->width, s->height, AL_GetChromaMode(fourcc), luma > chroma ? luma : chroma);

			pcm = pcm * 8 * rc->fps;
			if (pcm < rc->target) {
				fprintf(stderr, "Warning:specified TargetBitRate(%u) is too high for this use case and will be adjusted to %llu!!\n", rc->target, (unsigned long long)pcm);
				rc->target = rc->max = pcm;
			}
		}
		if ((s->qp_ctrl == 1 || s->qp_ctrl == 2) && rc->init_qp >= 0) {
			int hevc = type == 1;

			if (check_qp(rc->init_qp, "iCrPicQpOffset", s->cr_pic_qp, hevc ? "iCrSliceQpOffset" : NULL, hevc ? s->cr_slice_qp : 0)
			    || check_qp(rc->init_qp, "iCbPicQpOffset", s->cb_pic_qp, hevc ? "iCbSliceQpOffset" : NULL, hevc ? s->cb_slice_qp : 0))
				return -1;
		}
		if (rc->mode != RC_FIXQP) {
			uint32_t max = AL_sSettings_GetMaxCPBSize(s);

			if ((uint64_t)rc->cpb * rc->max / 90000 > max) {
				fprintf(stderr, "!! Warning specified CPBSize is higher than the Max CPBSize allowed for this level and will be adjusted !!\n");
				rc->cpb = max * 90000ull / rc->max;
			}
		}
	}
	if (rc->initial_delay > rc->cpb) {
		fprintf(stderr, "!! Warning specified InitialDelay is bigger than CPBSize and will be adjusted !!\n");
		rc->initial_delay = rc->cpb;
	}
	if (rc->mode == RC_FIXQP && rc->init_qp < 0)
		rc->init_qp = 30;

	if (!rc->max_size[1])
		rc->max_size[1] = rc->max_size[2];
	if (!rc->max_size[0])
		rc->max_size[0] = rc->max_size[1];
	if (!rc->max_size[1])
		rc->max_size[1] = rc->max_size[0];
	if (!rc->max_size[2])
		rc->max_size[2] = rc->max_size[1];
	return 0;
}

static int check_settings(struct codec_param *p)
{
	struct al_settings *s = &p->set;
#if ENC_T31
	int cpu = get_cpu_id(), small = cpu == 0x15 || cpu == 0x16, align = 16;
	int jpeg = s->profile == IMP_ENC_PROFILE_JPEG, max_w = small ? jpeg ? 4096 : 2304 : 2592, max_h = small && !jpeg ? 1296 : 4096;
#else
	const int small = 0, align = ENC_T40 ? 8 : 1, max_w = 4096, max_h = 4096;
#endif

	if (s->width < 16 || s->width > max_w || s->width % align || s->height < 8 || s->height > max_h) {
		fprintf(stderr, "invalid resolution(%dx%d) to encode\n", s->width, s->height);
		return -1;
	}
	switch (s->profile) {
	case IMP_ENC_PROFILE_AVC_BASELINE:
	case IMP_ENC_PROFILE_AVC_MAIN:
	case IMP_ENC_PROFILE_AVC_HIGH:
		s->level = clamp(s->level, 10, 51);
		break;
	case IMP_ENC_PROFILE_HEVC_MAIN:
		if (small)
			goto bad;
		s->level = clamp(s->level, 10, 50);
		s->tier = clamp(s->tier, 0, 1);
		break;
	case IMP_ENC_PROFILE_JPEG:
		break;
	default:
	bad:
		fprintf(stderr, "invalid profile(0x%x), only support avc baseline, avc main, avc high, %sjpeg\n", s->profile, small ? "" : "hevc high, ");
		return -1;
	}
	if (s->pic_format != IMP_ENC_PIC_FORMAT_400_8BITS && s->pic_format != IMP_ENC_PIC_FORMAT_420_8BITS && s->pic_format != IMP_ENC_PIC_FORMAT_422_8BITS) {
		fprintf(stderr, "invalid ePicFormat(0x%x) to encode\n", s->pic_format);
		return -1;
	}
	if (check_rc(s, &s->rc, p->fourcc) < 0) {
		fprintf(stderr, "valid rcParam failed\n");
		return -1;
	}
	if (check_gop(s, &s->gop) < 0) {
		fprintf(stderr, "valid gopParam failed\n");
		return -1;
	}
	for (int i = 0; i < s->nr_layers; i++) {
		void *layer = (char *)s + i * AL_LAYER_SIZE;

		if (AL_Settings_CheckValidity(s, layer, stderr)) {
			fprintf(stderr, "AL_Settings_CheckValidity failed\n");
			return -1;
		}
		if (AL_Settings_CheckCoherency(s, layer, p->fourcc, stderr) == -1) {
			fprintf(stderr, "Fatal coherency error in settings\n");
			return -1;
		}
	}
	return 0;
}

/* ---------------------------------------------------------------- hardware */
int AL_Codec_Create(void)
{
	if (g.board)
		return 0;
#ifdef CHIP_T41
	g.board = AL_Board_Create("/dev/avpu", 0x18, 0x14, 3);
#else
	g.board = AL_Board_Create("/dev/avpu", 0x8018, 0x8014, 5);
#endif
	if (!g.board) {
		fprintf(stderr, "AL_Board_Create failed\n");
		return -1;
	}
	ShowBoardInformation(g.board);
	g.mem = AL_DmaAlloc_Create("/dev/avpu");
	if (!g.mem) {
		fprintf(stderr, "createDmaAllocator failed\n");
		goto fail;
	}
	g.scheduler = AL_SchedulerCpu_Create(g.board, g.mem);
	if (!g.scheduler) {
		fprintf(stderr, "AL_SchedulerCpu_Create failed\n");
		goto fail;
	}
	g.lock = Rtos_CreateMutex();
#ifdef CHIP_T41
	if (!AL_HwTimerInit(g.timer, g.board, 1) || !g.lock) {
#else
	if (!AL_HwTimerInit(g.timer, g.board) || !g.lock) {
#endif
		fprintf(stderr, "AL_HwTimerInit failed\n");
		goto fail;
	}
#ifdef CHIP_T41
	if (AL_Lib_Encoder_Init(0)) {
		fprintf(stderr, "AL_Lib_Encoder_Init failed\n");
		goto fail;
	}
#endif
	return 0;
fail:
	AL_Codec_Destroy();
	return -1;
}

void AL_Codec_Destroy(void)
{
#ifdef CHIP_T41
	AL_Lib_Encoder_DeInit();
#endif
	if (g.scheduler)
		AL_SchedulerCpu_Destroy(g.scheduler);
	if (g.mem)
		AL_DmaAlloc_Destroy(g.mem);
	if (g.board)
		AL_Board_Destroy(g.board);
	if (g.lock)
		Rtos_DeleteMutex(g.lock);
	memset(&g, 0, sizeof g);
}

/* ---------------------------------------------------------------- streams of another channel */
/* Places inside the encoder library's own objects: the context of an encoder, and the channel object of
 * the scheduler behind it.  They change together with encfront and encsched. */
#if ENC_T31
enum { ENC_CHANNEL_ID = 0x18, ENC_SCHEDULER = 0xf25c, ENC_STREAM_CTX = 0xf27c, CHN_STREAM_MNGR = 0x2a50, CHN_OTHER_STREAM_MNGR = 0x12fd4 };
#elif defined CHIP_T41
enum { ENC_CHANNEL_ID = 0x18, ENC_SCHEDULER = 0xf6f8, ENC_STREAM_CTX = 0xf728, CHN_STREAM_MNGR = 0x5800, CHN_OTHER_STREAM_MNGR = 0x17ad8 };
#else
enum { ENC_CHANNEL_ID = 0x18, ENC_SCHEDULER = 0xf368, ENC_STREAM_CTX = 0xf388, CHN_STREAM_MNGR = 0x2a60, CHN_OTHER_STREAM_MNGR = 0x13234 };
#endif
#define FIELD(p, off) (*(void **)((char *)(p) + (off)))

static void *scheduler_channel(struct al_encoder *enc)
{
	void *ctx = enc->ctx;

	return GetChMngrCtx((char *)FIELD(ctx, ENC_SCHEDULER) + 4, *(uint8_t *)FIELD(ctx, ENC_CHANNEL_ID));
}

void *AL_Get_StreamMngrCtx(struct al_encoder *enc) { return FIELD(scheduler_channel(enc), CHN_STREAM_MNGR); }
void *AL_Get_StreampCtx(struct al_encoder *enc) { return enc->ctx; }

int AL_Set_StreamMngrCtx(struct al_encoder *enc, const struct codec_param *p)
{
	FIELD(scheduler_channel(enc), CHN_OTHER_STREAM_MNGR) = p->stream_mngr;
	return p->stream_mngr ? 0 : -1;
}

int AL_Set_StreampCtx(struct al_encoder *enc, const struct codec_param *p)
{
	FIELD(enc->ctx, ENC_STREAM_CTX) = p->stream_ctx;
	return p->stream_ctx ? 0 : -1;
}

/* ---------------------------------------------------------------- one codec */
int AL_Codec_Encode_SetDefaultParam(struct codec_param *p)
{
	struct al_settings *s = &p->set;

	memset(p, 0, sizeof *p);
	AL_Settings_SetDefaults(s);
	s->level = 50;
	s->cabac_idc = 1;
	s->rc.mode = RC_CBR;
	s->rc.initial_delay = 216000;
	s->rc.fps = 25;
	s->rc.clk = 1000;
	s->rc.target = s->rc.max = 700000;
	s->rc.init_qp = 25;
	s->gop.length = 25;
	s->aspect_ratio = 4;
	s->transfer = 1;
	s->matrix = 1;
	s->qp_ctrl = 1;
	AL_Settings_SetDefaultParam(s);
#ifdef CHIP_T41
	/* the encoder library's own defaults are for larger blocks, and no description of the colours */
	s->tools = IMP_ENC_TOOL_LF_X_TILE | IMP_ENC_TOOL_LF_X_SLICE | IMP_ENC_TOOL_LF;
	s->cu_max = s->tu_max = 5;
	s->cu_min = 3;
	s->tu_min = 2;
	s->jpeg_density[0] = s->jpeg_density[1] = 0;
	s->rc.lt_golden = 0;
	s->rc.options = 0x11;		/* scene change resilience and prevention */
	s->gop.idr_freq = 0x7fffffff;
	s->gop.r18 = 0;
	s->lda = 3;
	s->colour = 5;
#elif defined CHIP_T40
	s->options |= IMP_ENC_OPT_L2_CACHE;
	s->r42[4] = 50;
	s->r58[0xa] = s->r58[0xc] = 0;	/* the encoder library's own defaults are 1 and 1, 2, 3, 4 */
	s->gop.r18 = 0;
#endif
	p->streams = 1;
	p->r760 = 1;
	p->fourcc = 0x3231564e;		/* NV12 */
	p->src_ext = 1;
	p->height_align = 16;
	return 0x10;
}

/* called by the encoder library when a picture is finished */
void AL_Encoder_EndEncodingCallBack(void *user, struct al_buffer *stream, struct al_buffer *src)
{
	struct codec *c = user;
	struct enc_frame *f;
	unsigned err;

	if (!stream) {
		Rtos_SetEvent(c->eos);
		return;
	}
	if (!src)
		return;
	f = src->user;
	set_frame_time(&f->f, T_CODED, Rtos_GetTime());
	err = AL_Encoder_GetLastError(c->enc);
	if (err >= AL_ERROR) {
		/* the original ends the process here; let the channel drop the picture */
		fprintf(stderr, "%s:eProfile=0x%08x, uEncWidth=%u, uEncHeight=%u\n", AL_Encoder_ErrorToString(err), c->par.set.profile, c->par.set.width, c->par.set.height);
		f->error = err;
	} else if (err) {
		fprintf(stderr, "%s\n", AL_Encoder_ErrorToString(err));
	}
	if (c->pic_type != -1) {
		const int *meta = AL_Buffer_GetMetaData(stream, AL_META_PICTURE);

		if (meta)
			c->pic_type = meta[3];
		fprintf(stderr, "Picture Type %i\n", c->pic_type);
	}
	AL_Buffer_Ref(stream);
	Fifo_Queue(&c->streams, stream, AL_FOREVER);
	Fifo_Queue(&c->sources, src, AL_FOREVER);
}

static int init_streams(struct codec *c, struct al_allocator *mem)
{
	int i;

	c->stream_cfg = GetStreamBufPoolConfig(&c->par.set, 0, c->par.stream_ext, c->par.streams, c->par.stream_size);
#ifdef CHIP_T41
	if (c->shared_mem) {
		if (c->stream_cfg.meta && c->stream_cfg.size <= avpu_size && AL_sBufPool_Init(&c->stream_pool, mem, &c->stream_cfg, &alloc_avpu))
			goto created;
		/* the original gives the memory back to the system here, with other channels on it */
		if (c->stream_cfg.size > avpu_size)
			fprintf(stderr, "avpu size(%d) is smaller than standard(%d)\n", avpu_size, c->stream_cfg.size);
		fprintf(stderr, "AL_sBufPool_Init failed\n");
		return -1;
	}
#endif
	if (!c->stream_cfg.meta || !AL_BufPool_Init(&c->stream_pool, mem, &c->stream_cfg)) {
		fprintf(stderr, "AL_BufPool_Init failed\n");
		return -1;
	}
#ifdef CHIP_T41
created:
#endif
	for (i = 0; c->par.pic_type && i < c->stream_pool.nr; i++) {
		struct al_meta *m = AL_PictureMetaData_Create();

		if (!m || !AL_Buffer_AddMetaData(c->stream_pool.buf[i], m)) {
			if (m)
				m->destroy(m);
			fprintf(stderr, "AL_BufPool_Init failed\n");
			return -1;
		}
	}
	return 0;
}

/* bytes from line to line, -1: what the width needs */
static int src_pitch(const struct codec_param *p)
{
#ifdef CHIP_T41
	return p->direct ? 0x1000 : (p->set.src_width + 31) & ~31;
#else
	return -1;
#endif
}

static int init_sources(struct codec *c)
{
	struct al_settings *s = &c->par.set;
	struct al_frame_info info = GetFrameInfo(s);
	int align = c->par.height_align, height = -1;

	if (align > 1)
		height = (info.dim.height + align - 1) & -align;
	GetPixMapBufPollConfig(&c->src_cfg, &info, s->src_mode, c->par.streams + 1 + c->shared_mem + s->gop.nr_b, src_pitch(&c->par), height, c->par.src_ext);
	c->fourcc = c->src_cfg.fourcc;
	if (PixMapBufPollInit(&c->src_pool, g.mem, &c->src_cfg))
		return 0;
	fprintf(stderr, "PixMapBufPollInit failed\n");
	return -1;
}

static int give_streams(struct codec *c)
{
	int i;

	for (i = 0; i < c->stream_pool.nr; i++) {
		struct al_buffer *b = AL_BufPool_GetBuffer(&c->stream_pool, AL_BUF_NONBLOCK);
		int ok = b && AL_Encoder_PutStreamBuffer(c->enc, b);

		if (b)
			AL_Buffer_Unref(b);
		if (!ok)
			return -1;
	}
	return 0;
}

static int register_codec(struct codec *c)
{
	int i;

	Rtos_GetMutex(g.lock);
	for (i = 0; i < NR_CODECS && g.codec[i]; i++)
		;
	if (i < NR_CODECS)
		g.codec[i] = c;
	Rtos_ReleaseMutex(g.lock);
	if (i < NR_CODECS)
		return 0;
	fprintf(stderr, "AL_Codec_Encode_Register failed\n");
	return -1;
}

static void unregister_codec(struct codec *c)
{
	int i;

	Rtos_GetMutex(g.lock);
	for (i = 0; i < NR_CODECS; i++)
		if (g.codec[i] == c)
			g.codec[i] = NULL;
	Rtos_ReleaseMutex(g.lock);
}

/* order: the encoder returns its stream buffers to the pool, so it goes before the pools */
static void codec_free(struct codec *c)
{
	if (c->enc)
		AL_Encoder_Destroy(c->enc);
	if (c->streams.lock)
		Fifo_Deinit(&c->streams);
	if (c->sources.lock)
		Fifo_Deinit(&c->sources);
	if (c->src_pool.allocator)
		AL_BufPool_Deinit(&c->src_pool);
#ifdef CHIP_T41
	if (c->stream_pool.allocator && c->shared_mem)
		AL_sBufPool_Deinit(&c->stream_pool);
	else
#endif
	if (c->stream_pool.allocator)
		AL_BufPool_Deinit(&c->stream_pool);
	if (c->eos)
		Rtos_DeleteEvent(c->eos);
	free(c);
}

int AL_Codec_Encode_Create(struct codec **res, struct codec_param *p)
{
	struct al_allocator *mem = g.mem;
	struct codec *c;
	unsigned err;
	int pool;

	if (!g.board || !p) {
		fprintf(stderr, "%s: no codec\n", __func__);
		return -1;
	}
	c = calloc(1, sizeof *c);
	if (!c) {
		fprintf(stderr, "malloc AL_CodecEncode failed\n");
		return -1;
	}
	c->par = *p;
	if (c->par.streams < 1)
		c->par.streams = 1;
#ifdef CHIP_T41
	c->shared_mem = avpu_enable;
	if (c->shared_mem)
		c->par.streams = 1;
#endif
	c->pic_type = c->par.pic_type ? ENC_T41 ? 10 : 9 : -1;
	AL_Settings_SetDefaultParam(&c->par.set);
	if (check_settings(&c->par) < 0) {
		fprintf(stderr, "ValidateParam failed\n");
		goto fail;
	}
	c->eos = Rtos_CreateEvent(0);
	if (!c->eos)
		goto fail;
	pool = IMP_Encoder_GetPool(p->channel);
	if (pool >= 0)
		mem = AL_DmaAlloc_GetAllocator(pool);
	err = AL_Encoder_Create(&c->enc, g.scheduler, mem, &c->par.set, AL_Encoder_EndEncodingCallBack, c);
	if (err >= AL_ERROR) {
		fprintf(stderr, "AL_Encoder_Create failed, errorCode=%x:%s\n", err, AL_Encoder_ErrorToString(err));
		c->enc = NULL;
		goto fail;
	}
	if (TYPE(&p->set) != PROFILE_JPEG) {
		p->stream_mngr = AL_Get_StreamMngrCtx(c->enc);
		p->stream_ctx = AL_Get_StreampCtx(c->enc);
	} else if (p->share == 1) {
		if (AL_Set_StreamMngrCtx(c->enc, p) < 0 || AL_Set_StreampCtx(c->enc, p) < 0) {
			puts("Jpeg Set StreamMngrCtx failed");
			goto fail;
		}
		puts("set jpeg streamMngCtx suceess");
	}
	if (!g.mem->ops->ext_alloc || !g.mem->ops->ext_free || !g.mem->ops->ext_set)
		c->par.src_ext = c->par.stream_ext = 0;
	if (!shares_streams(&c->par) && init_streams(c, mem) < 0)
		goto fail;
	if (!Fifo_Init(&c->streams, c->par.streams) || !Fifo_Init(&c->sources, c->par.streams))
		goto fail;
	if (init_sources(c) < 0)
		goto fail;
	if (give_streams(c) < 0)
		goto fail;
	if (register_codec(c) < 0)
		goto fail;
	*res = c;
	return 0;
fail:
	codec_free(c);
	return -1;
}

void AL_Codec_Encode_Destroy(struct codec *c)
{
	if (!c)
		return;
	if (AL_Encoder_Process(c->enc, NULL, NULL))
		Rtos_WaitEvent(c->eos, AL_FOREVER);
	unregister_codec(c);
	codec_free(c);
}

/* -1: the picture was not taken and stays with the caller */
int AL_Codec_Encode_Process(struct codec *c, struct enc_frame *f)
{
	struct al_buffer *b;

	if (!f) {
		AL_Encoder_Process(c->enc, NULL, NULL);
		return 0;
	}
	if (f->f.fourcc != c->fourcc || (!c->par.src_ext && f->f.size > c->src_cfg.size)) {
		fprintf(stderr, "%s: picture %08x with %u bytes, not %08x with %u\n", __func__, f->f.fourcc, f->f.size, c->fourcc, c->src_cfg.size);
		return -1;
	}
	b = AL_BufPool_GetBuffer(&c->src_pool, AL_BUF_BLOCK);
	if (!b)
		return -1;
	b->user = f;
	if (b->ext && IS_DIRECT(&f->f))
		;	/* never in memory */
	else if (b->ext)
		g.mem->ops->ext_set(g.mem, b->handle[0], f->f.vaddr, f->f.paddr, f->f.size);
	else
		memcpy(g.mem->ops->get_vaddr(g.mem, b->handle[0]), (void *)(uintptr_t)f->f.vaddr, f->f.size);
	if (AL_Encoder_Process(c->enc, b, NULL))
		return 0;
	AL_Buffer_Unref(b);
	return -1;
}

int AL_Codec_Encode_Commit_FilledFifo(struct codec *c)
{
	Fifo_Decommit(&c->streams);
	Fifo_Decommit(&c->sources);
	return 0;
}

int AL_Codec_Encode_GetStream(struct codec *c, struct al_buffer **stream, struct al_buffer **src)
{
	*stream = Fifo_Dequeue(&c->streams, AL_FOREVER);
	*src = Fifo_Dequeue(&c->sources, AL_FOREVER);
	return *stream && *src ? 0 : -1;
}

int AL_Codec_Encode_ReleaseStream(struct codec *c, struct al_buffer *stream, struct al_buffer *src)
{
	AL_Buffer_Unref(src);
	AL_Encoder_PutStreamBuffer(c->enc, stream);
	AL_Buffer_Unref(stream);
	return 0;
}

int AL_Codec_Encode_GetSrcFrameCntAndSize(struct codec *c, int *count, int *size)
{
	*count = c->src_cfg.nr;
	*size = c->src_cfg.size;
	return 0;
}

int AL_Codec_Encode_GetSrcStreamCntAndSize(struct codec *c, int *count, int *size)
{
	*count = c->stream_cfg.nr;
	*size = c->stream_cfg.size;
	return 0;
}

/* ---------------------------------------------------------------- changes while coding */
#ifdef CHIP_T41
#define P "AL_"		/* the messages differ in this */
#else
#define P
#endif
#define BOUNDS_FAILED (ENC_T41 ? "AL_Encoder_SetQPBounds" : "Encoder_SetQpBounds")
#define result(ok, ...) ((ok) ? 0 : (fprintf(stderr, __VA_ARGS__), -1))

#ifndef CHIP_T41
int AL_Codec_Encode_GetRcParam(struct codec *c, struct al_rc *rc)
{
	AL_Encoder_GetRcParam(c->enc, rc);
	return 0;
}

int AL_Codec_Encode_SetRcParam(struct codec *c, struct al_rc *rc)
{
	uint32_t bits = c->src_cfg.size * 8;

	if (check_rc(&c->par.set, rc, c->par.fourcc) < 0)
		return result(0, "Validate RcParam failed\n");
	if (has_bitrate(rc)) {
		if (rc->max > bits) {
			printf("Warning:%s:uMaxBitRate(%db)>streamBuf(%db)\n", __func__, rc->max, bits);
			rc->max = bits;
		}
		if (rc->target > bits) {
			printf("Warning:%s:uTargetBitRate(%db)>streamBuf(%db)\n", __func__, rc->target, bits);
			rc->target = bits;
		}
	}
	fprintf(stderr, "pRCParam->pMaxPictureSize[AL_SLICE_I]=%d, pCodecEncode->m_SrcBufPoolConfig.zBufSize * 8 / 1.2=%d\n", rc->max_size[2], (uint32_t)(bits / 1.2));
	if (rc->max_size[2] >= bits / 1.2)
		rc->max_size[2] = bits / 1.2;
	c->par.set.rc = *rc;
	AL_Encoder_SetRcParam(c->enc, rc);
	return 0;
}

int AL_Codec_Encode_GetFrameRate(struct codec *c, uint16_t *fps, uint16_t *clk)
{
	AL_Encoder_GetFrameRate(c->enc, fps, clk);
	return 0;
}
#endif

int AL_Codec_Encode_SetFrameRate(struct codec *c, uint16_t fps, uint16_t clk)
{
	c->par.set.rc.fps = fps;
	c->par.set.rc.clk = clk;
	return result(AL_Encoder_SetFrameRate(c->enc, fps, clk), P "Encoder_SetFrameRate failed, uFrameRate=%u, uClkRatio=%u\n", fps, clk);
}

static void note_qp(struct al_rc *rc, int type, int min, int max)
{
	rc->min_qp[type] = min;
	rc->max_qp[type] = max;
}

int AL_Codec_Encode_SetQpBounds(struct codec *c, int min, int max)
{
	max = clamp(max, 0, 51);
	min = clamp(min, 0, max);
	note_qp(&c->par.set.rc, AL_QPS - 1, min, max);	/* T41: I pictures only, as the original */
	return result(AL_Encoder_SetQPBounds(c->enc, min, max), "%s failed, iMinQP=%d, iMaxQP=%d\n", BOUNDS_FAILED, min, max);
}

#if ENC_T31
int AL_Codec_Encode_SetQp(struct codec *c, int qp) { return result(AL_Encoder_SetQP(c->enc, qp), "Encoder_SetQp failed, iQP = %d\n", qp); }

int AL_Codec_Encode_SetQpIPDelta(struct codec *c, int delta)
{
	c->par.set.rc.ip_delta = delta;
	return result(AL_Encoder_SetQPIPDelta(c->enc, delta), "Encoder_SetQPIPDelta failed, uIPDelta = %d\n", delta);
}
#elif ENC_T41
/* I and P pictures; B pictures are not made */
int AL_Codec_Encode_SetQpBoundsPerFrameType(struct codec *c, int min_i, int max_i, int min_p, int max_p)
{
	max_i = clamp(max_i, 0, 51);
	max_p = clamp(max_p, 0, 51);
	min_i = clamp(min_i, 0, max_i);
	min_p = clamp(min_p, 0, max_p);
	note_qp(&c->par.set.rc, SLICE_I, min_i, max_i);
	note_qp(&c->par.set.rc, SLICE_P, min_p, max_p);
	if (!AL_Encoder_SetQPBoundsPerFrameType(c->enc, min_i, max_i, SLICE_I))
		return result(0, "AL_Encoder_SetQPBoundsPerFrameType failed, iMinQP_I=%d, iMaxQP_I=%d\n", min_i, max_i);
	return result(AL_Encoder_SetQPBoundsPerFrameType(c->enc, min_p, max_p, SLICE_P), "AL_Encoder_SetQPBoundsPerFrameType failed, iMinQP_P=%d, iMaxQP_P=%d\n", min_p, max_p);
}

int AL_Codec_Encode_SetMaxPictureSize(struct codec *c, uint32_t i, uint32_t p)
{
	c->par.set.rc.max_size[SLICE_P] = p;
	c->par.set.rc.max_size[SLICE_I] = i;
	return result(AL_Encoder_SetMaxPictureSizePerFrameType(c->enc, i, SLICE_I) && AL_Encoder_SetMaxPictureSizePerFrameType(c->enc, p, SLICE_P), "AL_Codec_Encode_SetMaxPictureSize failed\n");
}
#else
int AL_Codec_Encode_SetSei(struct codec *c, uint32_t flags, uint8_t *uuid, uint8_t *data, int size, int always)
{
	return result(AL_Encode_SetSei(c->enc, flags, uuid, data, size, always), "Encoder_SetSei failed\n");
}

int AL_Codec_Encode_GetSei(struct codec *c, uint32_t *flags, struct al_sei *sei)
{
	return result(AL_Encode_GetSei(c->enc, flags, sei), "Encoder_SetSei failed\n");
}
#endif

int AL_Codec_Encode_SetBitRate(struct codec *c, uint32_t target, uint32_t max)
{
	struct al_rc *rc = &c->par.set.rc;

	rc->target = target;
	if (rc->mode == RC_CBR)
		rc->max = target;
	else if (has_bitrate(rc))
		rc->max = max;
#ifdef CHIP_T41
	return result(AL_Encoder_SetMaxBitRate(c->enc, target, max), "AL_Encoder_SetMaxBitRate failed\n");
#else
	return result(AL_Encoder_SetBitRate(c->enc, target, max), "Encoder_SetBitRate failed\n");
#endif
}

int AL_Codec_Encode_RestartGop(struct codec *c)
{
#ifdef CHIP_T41
	return result(AL_Encoder_RestartGop(c->enc), "AL_Encoder_RestartGop failed\n");
#else
	AL_Encoder_RestartGop(c->enc);
	return 0;
#endif
}

#ifndef CHIP_T41
int AL_Codec_Encode_GetGopParam(struct codec *c, struct al_gop *gop)
{
	AL_Encoder_GetGopParam(c->enc, gop);
	return 0;
}
#endif

int AL_Codec_Encode_SetGopParam(struct codec *c, struct al_gop *gop)
{
	if (check_gop(&c->par.set, gop) < 0)
		return result(0, "Validate GopParam failed\n");
	c->par.set.gop = *gop;
#ifdef CHIP_T41
	if (!AL_Encoder_SetGopLength(c->enc, gop->length))
		return result(0, "AL_Encoder_SetGopLength failed\n");
	return result(AL_Encoder_SetFreqIDR(c->enc, gop->idr_freq), "AL_Encoder_SetFreqIDR failed\n");
#else
	return result(AL_Encoder_SetGopParam(c->enc, gop), "Encoder_SetGopParam failed\n");
#endif
}

int AL_Codec_Encode_SetGopLength(struct codec *c, uint16_t length)
{
	c->par.set.gop.length = length;
	return result(AL_Encoder_SetGopLength(c->enc, length), P "Encoder_SetGopLength failed\n");
}

/* the next picture becomes the long term reference */
/* so many pictures may stay in the encoder until a later one comes */
__attribute__((visibility("hidden"))) int codec_nr_b(struct codec *c) { return c->par.set.gop.nr_b; }
__attribute__((visibility("hidden"))) void codec_use_long_term(struct codec *c) { AL_Encoder_NotifyUseLongTerm(c->enc); }
