/* SPDX-License-Identifier: MIT */
#ifndef JPEGD_H
#define JPEGD_H
#include <stddef.h>
#include <stdint.h>

/* tables of a picture, in the form that the unit's registers take */
struct jpeg_tables {
	uint32_t head;			/* number of components - 1, 4: restart markers are used */
	uint32_t nr_mbs, restart;	/* both - 1 */
	uint32_t comp[4];		/* blocks - 1 << 4 | quantization table << 2 | DC table << 1 | AC table */
	/* Huffman tables, in this order: AC 0, DC 0, AC 1, DC 1 */
	uint32_t min_code[4][16];	/* the smallest code of every length */
	uint32_t offset[4][16];		/* place of its symbol in symbol[], minus the code */
	uint32_t symbol[336];
	uint32_t quant[4][64];		/* zigzag order */
};

struct jpegd {
	int fd;
	uint32_t node[15];		/* struct channel_node of the driver */
	int size;			/* bytes of a frame */
	uint32_t max_mbs;		/* room in the unit's picture */
	uint32_t mem;			/* video memory: picture, chroma, register list */
	uint32_t luma, chroma, *list;
	int width, height;		/* of the last picture whose header was good */
	struct jpeg_tables tables;
};

void jpegd_error(const char *module, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Reads the header into d->tables, width, height and copies the scan with an end marker to out.  Returns 0 or -1. */
int jpegd_read_header(struct jpegd *d, const uint8_t *in, size_t len, uint8_t *out, size_t room);

struct jpegd *jpegd_open(int csp, int width, int height);
void jpegd_close(struct jpegd *);
/* Decodes to NV12 at out and sets width and height, if it comes as far as the unit.  The caller holds bsbufsem. */
int jpegd_decode(struct jpegd *, const uint8_t *in, int len, uint8_t *out, uint32_t *width, uint32_t *height);

#define ALIGN_UP(x, a) (((x) + (a) - 1) & -(a))

/* only NV12 works; the others appear in an error text */
#if defined CHIP_T10 || defined CHIP_T20
enum { CSP_I420 = 0, CSP_NV12 = 1, CSP_NV21 = 2 };
#else
enum { CSP_I420 = 1, CSP_NV12 = 4, CSP_NV21 = 5 };
#endif
#endif
