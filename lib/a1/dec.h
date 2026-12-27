/* SPDX-License-Identifier: MIT */
#ifndef A1_DEC_H
#define A1_DEC_H

#include "dev.h"
#include "frame.h"
#include "h264.h"
#include "h265.h"

#define DPB_MAX			16
/* those of the DPB and the one being decoded */
#define SURFACES		(DPB_MAX + 1)
#define FRAMES_HELD_DEFAULT	4
#define FRAMES_HELD_MAX		16
/* as far as QEMU's model looks for them */
#define PARAMS_MAX		2048
#define QUEUE_MAX		(DPB_MAX + 1 + FRAMES_HELD_MAX)

struct vc_buf {
	int fd;
	uint32_t addr, size;
	uint8_t *map;
};

/* A picture as the core keeps it to predict from: tiles and motion vectors */
struct surface {
	struct vc_buf buf;
	bool used;
};

enum ref { REF_NONE, REF_SHORT, REF_LONG };

struct picture {
	int32_t poc;
	int32_t poc_top, poc_bottom;	/* H.264 */
	enum ref ref;
	bool output;
	bool skipped;		/* the encoder left it out */
	uint32_t latency;
	uint16_t frame_num;
	int32_t frame_num_wrap;
	uint8_t long_idx;
	struct surface *surface;	/* NULL if it was never received */
	struct frame *frame;
};

/* What the register setup needs beside the parameter sets and the DPB */
struct job {
	uint32_t surface;		/* the one being written */
	struct {
		uint32_t surface;
		int32_t poc, poc_top, poc_bottom;
		uint16_t number;	/* H.264: frame_num or long-term index */
		bool long_term;
	} refs[DPB_MAX];
	unsigned int num_refs;
	bool missing;
	int32_t poc, poc_top;
	/* H.264: the initial B lists, as entries of refs[] */
	uint8_t init_b[2][DPB_MAX];
	unsigned int num_init_b;
	/* H.265: how refs[] splits into the three current lists */
	unsigned int num_before, num_after, num_long;

	uint32_t stream, stream_size;	/* the buffer */
	uint32_t stream_len;		/* the slices, at its start */
	uint32_t tables;
	uint32_t edges;			/* H.265: between tile columns */
	uint32_t out, out_width, out_height, out_stride;
};

/* Where things are in a surface. Tiles are 4x4, `stride` is a row of them */
struct layout {
	uint32_t stride;
	uint32_t chroma, mv;
	/* H.265: compression tables, which the core wants even if unused */
	uint32_t luma_table, chroma_table;
	uint32_t size;
};

struct a1_dec {
	struct a1_dec_config config;
	int vc;

	struct h264_params h264;
	struct h265_params h265;
	struct h264_sps h264_sps;
	struct h265_sps h265_sps;	/* the sequence's */

	/* the sequence */
	bool started;
	bool sequence_ended;
	uint32_t coded_width, coded_height;
	uint32_t x, y, width, height;
	uint32_t color_flags;
	unsigned int dpb_size, num_reorder;
	uint32_t max_latency;

	struct picture dpb[DPB_MAX + 1];
	unsigned int num_pics;
	struct surface surfaces[SURFACES];
	struct layout layout;
	struct frame_pool *pool;
	size_t memory;

	struct frame *queue[QUEUE_MAX];
	unsigned int queue_head, queue_len;

	/* the picture being put together */
	struct h264_slice h264_slice;
	struct h265_slice h265_slice;
	bool pending;		/* its first slice was accepted */
	bool pending_damaged;
	uint32_t last_mb;
	int64_t pts;

	struct vc_buf stream;
	bool stream_open;
	uint32_t stream_len;
	/* the parameter sets since the last picture, see stream_close() */
	uint8_t params[PARAMS_MAX];
	uint32_t params_len;
	struct vc_buf tables, edges;

	/* H.264 picture order and numbers */
	int32_t prev_poc_msb;
	uint32_t prev_poc_lsb;
	uint32_t prev_frame_num, prev_ref_frame_num;
	int32_t prev_frame_num_offset;
	bool prev_mmco5;
	/* H.265 */
	int32_t prev_tid0_poc;
	bool skip_rasl;
	/* H.264 after a start at an I picture: what comes before it is lost */
	int32_t first_poc;

	uint32_t regs[VC_REGS];
};

/* H.264: all of them; H.265: tile sizes, then the scaling lists */
#define TABLES_SIZE		4096
#define TABLES_SCALING		2048

/* vc8000d.c */
int vc_check_id(int vc, bool any);
void vc_layout_h264(struct layout *l, uint32_t width, uint32_t height);
void vc_layout_h265(struct layout *l, uint32_t width, uint32_t height);
uint32_t vc_edges_size(uint32_t height, unsigned int cols);
void vc_setup_h264(struct a1_dec *dec, const struct job *job);
void vc_setup_h265(struct a1_dec *dec, const struct job *job,
		   const struct h265_pps *pps);

#endif
