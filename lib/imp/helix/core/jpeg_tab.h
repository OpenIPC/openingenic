/* SPDX-License-Identifier: MIT */
#ifndef JPEG_TAB_H
#define JPEG_TAB_H

#include <stdint.h>

/* The Huffman tables of ITU-T T.81 annex K.3; 0 luma, 1 chroma. */
struct jpeg_huffman {
	uint8_t bits[16];	/* number of codes of length 1 to 16 */
	uint8_t val[162];
};

extern const struct jpeg_huffman jpeg_huff_dc[2], jpeg_huff_ac[2];

#endif /* JPEG_TAB_H */
