/* SPDX-License-Identifier: MIT */
/* Small helpers.  Weak, because the image part brings some of them along, too. */
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
#include "base.h"
#include "chip.h"

#define WEAK __attribute__((weak))

void c_log(int level, const char *fmt, ...)
{
	static const char *const name[] = { "error", "warning", "info" };
	va_list ap;

	if (level > 2) return;
	va_start(ap, fmt);
	fprintf(stderr, "icommon[%s]: ", level < 0 ? "unknown" : name[level]);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

WEAK uint32_t c_align(uint32_t v, uint32_t to) { return (v + to - 1) & -to; }

WEAK int c_clip3(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

WEAK void c_reduce_fraction(uint32_t *num, uint32_t *den)
{
	uint32_t a = *num, b = *den;

	if (!a || !b) return;
	while (b) {
		uint32_t r = a % b;
		a = b;
		b = r;
	}
	*num /= a;
	*den /= a;
}

/* May the code use 128-bit vectors?  The file switches it off for tests. */
#if HAVE_SIMD
WEAK int is_has_simd128(void)
{
	if (!cpuinfo_has_mxu2()) {
		unsigned id = get_cpu_id();

		if (id > 31 || !(SIMD_CHIPS >> id & 1)) return 0;
	}
	return access("/tmp/closesimd", F_OK) != 0;
}
#endif
