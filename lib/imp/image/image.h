/* SPDX-License-Identifier: MIT
 * Image scaling, rotation and copying on NV12 frames. */
#ifndef IMAGE_H
#define IMAGE_H
#include <stdint.h>

/* Scale the w x h frame src into the dw x dh frame dst, bilinear with weights
 * in sixteenths.  If crop is set, the source is only the cw x ch window that
 * starts off bytes into the luma plane.  tmp holds 4*(dw+dh) uint16_t. */
typedef void resize_fn(const uint8_t *src, uint8_t *dst, int w, int h, int dw,
	int dh, uint8_t crop, int off, int cw, int ch, int unused, uint16_t *tmp);
resize_fn c_resize_c, c_resize_simd;

/* Decimate by xstep/16, ystep/16 with a box filter of 4x4 (16) or of the
 * eight neighbours (8) for luma and nearest for chroma.  pad adds 8 lines. */
typedef int scaler_fn(const uint8_t *sy, uint8_t *dy, const uint8_t *suv,
	uint8_t *duv, uint16_t stride, int unused, uint16_t dw, uint16_t dh,
	uint8_t xstep, uint8_t ystep, uint8_t pad);
scaler_fn nv12_scaler_16, nv12_scaler_8;

void nv12_rotate_init(int w, int h);
void nv12_left_rotate_90(void *unused, const uint8_t *src, uint8_t *dst);
void nv12_right_rotate_90(void *unused, const uint8_t *src, uint8_t *dst);

/* T21, T23 */
void nv12_scaler_8_init(uint16_t sw, uint16_t sh, uint16_t dw, uint16_t dh,
	int stride, int *rows, int *cols);
int nv12_scaler_8_v3(const uint8_t *sy, uint8_t *dy, const uint8_t *suv,
	uint8_t *duv, int unused1, int unused2, uint16_t dw, uint16_t dh,
	const int *rows, const int *cols, uint8_t pad);
scaler_fn nv12_scaler_8_v4;

int nv12_copyto_yuyv422(const uint8_t *src, uint8_t *dst, uint32_t w, int h);
void jz_memcpy(const void *src, void *dst, uint32_t n);

void c_reduce_fraction(uint32_t *n, uint32_t *d);
void c_reduce_fraction64(uint64_t *n, uint64_t *d);

/* T10, T20, T30: noise reduction map, see filter2d.c */
typedef void filter2d_fn(uint8_t *map, uint8_t *still, const uint8_t *img,
	const uint8_t *ref, int w, int h, int bh, int bw, int stepy, int stepx,
	int r, int hot, int cell, int hits, int wide, int unused, int limit,
	int busy, int bh2, int bw2, int stepy2, int stepx2, int r2, int less, int busy2);
filter2d_fn filter2D, filter2D_SIMD;
void ncuSAD(uint8_t *map, const uint8_t *a, const uint8_t *b, int w, int h, int thr);

/* T41 */
void cropYuv420sp(const uint8_t *src, uint8_t *dst, int w, int h, int x0, int y0,
	int x1, int y1);

int is_has_simd128(void);
int is_support_simd128(void);
int get_cpu_id(void);	/* system part */
#endif
