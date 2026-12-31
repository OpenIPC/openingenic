/* SPDX-License-Identifier: MIT */
/* T41's JPEG core behind /dev/soc_vpu: one picture in memory or from the ISP in, one JPEG file out. */
#ifndef IJPEGE_H
#define IJPEGE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

enum { IJPEGE_NV12 = 4, IJPEGE_T420 = 6 };	/* T420: tiled */

typedef void ijpege_log_fn(const char *name, int level, const char *fmt, va_list);

struct ijpege_param {
	int chip;			/* 0 or 1, no difference */
	int mapped;			/* 1: the unit works on virtual addresses; not supported */
	int r08;
	int no_copy;			/* 0: the library copies the picture first; not supported */
	int device;			/* no more than 0 */
	int width, height;
	int csp;
	int quality;			/* number of the built-in table, 0 to 2 */
	ijpege_log_fn *log;
	const char *name;
	int log_level;
	uint32_t (*alloc)(int size, int align);
	void (*free)(uint32_t vaddr);
	uint32_t (*to_phys)(uint32_t vaddr);
	uint32_t (*to_virt)(uint32_t paddr);
	uint8_t exact_stride;		/* the lines lie width bytes apart, not the next multiple of 32 */
};

struct ijpege_picture {
	uint32_t type, r04;
	int csp, planes;
	uint32_t stride[4], lines[4];	/* checked, but not used */
	uint32_t r30[4];
	uint32_t plane[4];		/* virtual; NV12 from the ISP: physical, from 0x80000000 on */
	uint32_t r50[8];
};

struct ijpege_nal {
	uint32_t size;
	uint8_t *data;
};

struct ijpege_ql {
	uint8_t user;			/* use this table */
	uint8_t r01[7];
	uint8_t table[128];		/* luma, chroma, in zigzag order */
};

/* struct channel_node of the driver */
struct ijpege_node {
	uint32_t clist, vlist;		/* the kernel's */
	uint32_t wait;			/* ms */
	uint32_t channel;
	uint32_t unit;
	uint32_t codec;
	uint32_t phase;
	uint32_t status;
	uint32_t length;		/* of the stream */
	uint32_t list;			/* physical */
	uint32_t thread;
	uint32_t cost;
	uint32_t n_flag, n_addr;
	uint32_t source;		/* 3: straight from the ISP */
};

struct ijpege_core {
	uint8_t r0000[0x30f8];
	struct ijpege_node node;
};

/* What the encoder channel sets itself lies where the original has it: core->node.source and out. */
struct ijpege {
	struct ijpege_param par;
	uint8_t r044[0x40];
	struct ijpege_core *core;
	uint8_t r088[0x230];
	uint8_t *out;			/* room for the stream buffer and IJPEGE_HEADERS */
	struct ijpege_priv *priv;
};
#define IJPEGE_HEADERS	607

_Static_assert(sizeof(struct ijpege_param) == 0x44, "struct ijpege_param");
_Static_assert(sizeof(struct ijpege_picture) == 0x70, "struct ijpege_picture");
_Static_assert(sizeof(struct ijpege_node) == 0x3c, "struct channel_node");
_Static_assert(offsetof(struct ijpege, core) == 0x84, "ijpege.core");
_Static_assert(offsetof(struct ijpege_core, node.source) == 0x3130, "ijpege_core.node.source");
_Static_assert(offsetof(struct ijpege, out) == 0x2b8, "ijpege.out");

void ijpege_param_default(struct ijpege_param *);
struct ijpege *ijpege_init(const struct ijpege_param *);
void ijpege_deinit(struct ijpege *);
/* 0: *nal has the picture in h->out.  The last argument is not used. */
int ijpege_encode(struct ijpege *h, struct ijpege_nal **nal, int *nr, const struct ijpege_picture *, struct ijpege_picture *);
/* what: 0, the quantiser table; in effect with the next picture */
int ijpege_set_param(struct ijpege *, int what, const struct ijpege_ql *);
int ijpege_get_param(struct ijpege *, int what, struct ijpege_ql *);

#endif /* IJPEGE_H */
