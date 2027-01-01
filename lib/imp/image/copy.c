/* SPDX-License-Identifier: MIT */
#include <string.h>
#include "image.h"

/* NV12, whose chroma starts after a multiple of 16 lines, to packed YUYV */
int nv12_copyto_yuyv422(const uint8_t *src, uint8_t *dst, uint32_t w, int h)
{
	const uint8_t *uv = src + ((h+15) & -16)*w;
	unsigned x;
	int y;

	for (y=0; y<h; y++, src += w&~1) {
		const uint8_t *c = uv + y/2*w;
		for (x=0; x<w/2; x++, dst += 4) {
			dst[0] = src[2*x];
			dst[1] = c[2*x];
			dst[2] = src[2*x+1];
			dst[3] = c[2*x+1];
		}
	}
	return 0;
}

#ifdef T31
/* Mind the order of the arguments.  The original copies blocks of 64 bytes
 * and never stops if n is less than that. */
void jz_memcpy(const void *src, void *dst, uint32_t n)
{
	memcpy(dst, src, n);
}
#endif

#ifdef T41
/* cut the window (x0,y0)-(x1,y1) out of an NV12 frame with lines of w bytes */
void cropYuv420sp(const uint8_t *src, uint8_t *dst, int w, int h, int x0, int y0,
	int x1, int y1)
{
	const uint8_t *uv = src + w*h + w/2*y0 + x0;
	uint8_t *duv = dst + (y1-y0)*(x1-x0);
	int n = x1-x0;

	for (src += w*y0+x0; y0<y1; y0++, src += w, dst += n) {
		memcpy(dst, src, n);
		if (y0 & 1) continue;
		memcpy(duv, uv, n);
		uv += w;
		duv += n;
	}
}
#endif
