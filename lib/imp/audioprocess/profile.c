/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "profile.h"

/* The whole file, terminated by 0. */
static char *read_file(const char *file)
{
	FILE *f = fopen(file, "r");
	char *text = 0;
	long n = -1;

	if (!f) {
		printf("fopen error file %s: %s\n", file ? file : "(null)", strerror(errno));
		return 0;
	}
	if (!fseek(f, 0, SEEK_END)) n = ftell(f);
	if (n < 0 || fseek(f, 0, SEEK_SET)) {
		printf("ERROR:Calculated length of the %s failed\n", file);
	} else if (!(text = malloc(n + 1))) {
		puts("ERROR: file buffer malloc failed");
	} else {
		n = fread(text, 1, n, f);
		text[n] = 0;
	}
	fclose(f);
	return text;
}

/*
 * As the closed library reads it: a section begins at the first place where its name stands, with or without
 * brackets, and ends at the next '['. A key is its name with '=' right behind it, the value is all up to the end of
 * the line.
 */
int read_profile(const char *file, const char *section, const char *key, char value[PROFILE_VALUE])
{
	char *text, *s, *end;
	size_t n = strlen(key);
	int r = -1;

	if (!(text = read_file(file))) return -1;
	if (!(s = strstr(text, section))) {
		printf("ERROR: serch the %s token failed\n", section);
		goto out;
	}
	if ((end = strchr(s, '['))) *end = 0;
	while ((s = strstr(s, key)) && s[n] != '=') s += n;
	if (!s) {
		printf("ERROR: no %s this parameter in %s file\n", key, file);
		goto out;
	}
	s += n + 1;
	r = strcspn(s, "\n");
	if (r >= PROFILE_VALUE) r = PROFILE_VALUE - 1;
	memcpy(value, s, r);
	value[r] = 0;
out:
	free(text);
	return r;
}
