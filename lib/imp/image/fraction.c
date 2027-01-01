/* SPDX-License-Identifier: MIT */
#include "image.h"

/* divide both by their greatest common divisor; nothing if one is zero */
void c_reduce_fraction(uint32_t *n, uint32_t *d)
{
	uint32_t a = *n, b = *d, t;
	if (!a || !b) return;
	while ((t = a%b)) a = b, b = t;
	*n /= b;
	*d /= b;
}

void c_reduce_fraction64(uint64_t *n, uint64_t *d)
{
	uint64_t a = *n, b = *d, t;
	if (!a || !b) return;
	while ((t = a%b)) a = b, b = t;
	*n /= b;
	*d /= b;
}
