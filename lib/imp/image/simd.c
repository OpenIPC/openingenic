/* SPDX-License-Identifier: MIT
 * May the MXU code be used? */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "image.h"

/* chips by get_cpu_id() */
#if defined(T10) || defined(T20)
#define HAS	0x00001d
#define SUPPORT	0x000009
#elif defined(T21) || defined(T23)
#define HAS	0x0007dd
#define SUPPORT	0x000789
#elif defined(T30)
#define HAS	0x000fdd
#define SUPPORT	0x000f89
#elif defined(T31)
#define HAS	0xff87dd
#define SUPPORT	0xff0789
#endif

#ifdef HAS
static int cpuinfo_has_mxu2(void)
{
	char line[512], *p;
	int found = 0;
	FILE *f = fopen("/proc/cpuinfo", "r");

	if (!f) return 0;
	while (!found && fgets(line, sizeof line, f))
		found = (p = strstr(line, "ASEs implemented")) && strstr(p, "mxu_v2");
	fclose(f);
	return found;
}

static int allowed(uint32_t chips)
{
	if (!cpuinfo_has_mxu2()) {
		unsigned id = get_cpu_id();
		if (id > 31 || !(chips>>id & 1)) return 0;
	}
	/* a switch for tests */
	return access("/tmp/closesimd", F_OK) != 0;
}

int is_has_simd128(void) { return allowed(HAS); }
int is_support_simd128(void) { return allowed(SUPPORT); }
#endif
