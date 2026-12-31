/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chip.h"
#include "profile.h"

char pathbuff[128] = "/etc/webrtc_profile.ini";

#if GEN3

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* The whole file as a string. */
static char *load(FILE *f, const char *file, long *size)
{
	char *s;

	if (fseek(f, 0, SEEK_END) || (*size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) {
		printf("ERROR:Calculated length of the %s failed\n", file);
		return 0;
	}
	/* fix: there was no room for the end of the string */
	s = calloc(*size + 1, 1);
	if (s) fread(s, 1, *size, f);
	else puts("ERROR: file buffer malloc failed");
	return s;
}

/* Find "key=" between p and end; a key can also be the end of a longer name. */
static char *find_key(char *p, const char *end, const char *key)
{
	size_t n = strlen(key);

	while ((p = strstr(p, key)) && p + n < end) {
		if (p[n] == '=') return p;
		p += n;
	}
	return 0;
}

/* A section, found by its name anywhere, goes up to the next '['. */
static char *section_end(char *p)
{
	char *e = strchr(p, '[');
	return e ? e : p + strlen(p);
}

static int get(const char *file, const char *section, const char *key, char *value, size_t room)
{
	FILE *f = fopen(file, "r");
	char *buf, *p;
	long size;
	int r = -1;

	if (!f) {
		printf("fopen error file %s: %s\n", file, strerror(errno));
		return -1;
	}
	buf = load(f, file, &size);
	fclose(f);
	if (!buf) return -1;
	if (!(p = strstr(buf, section))) {
		printf("ERROR: serch the %s token failed\n", section);
	} else if (!(p = find_key(p, section_end(p), key))) {
		printf("ERROR: no %s this parameter in %s file\n", key, file);
	} else {
		p += strlen(key) + 1;
		/* up to the next section too, if there is no new line */
		*section_end(p) = 0;
		p[strcspn(p, "\n")] = 0;
		r = strlen(p);
		if (r < room) strcpy(value, p);
		else r = -1;
	}
	free(buf);
	return r;
}

int read_profile(const char *file, const char *section, const char *key, char *value)
{
	int r;

	pthread_mutex_lock(&lock);
	r = get(file, section, key, value, -1);
	pthread_mutex_unlock(&lock);
	return r;
}

/* fix: a long line in the file ran over the buffers of the effects */
int profile_get(const char *section, const char *key, char *value, int size)
{
	int r;

	pthread_mutex_lock(&lock);
	r = get(pathbuff, section, key, value, size);
	pthread_mutex_unlock(&lock);
	return r;
}

int profile_on(const char *section, const char *key)
{
	char s[64];

	if (profile_get(section, key, s, sizeof s) < 0) return -1;
	return !strcmp(s, "true");
}

static int put(const char *file, const char *section, const char *key, const char *value)
{
	FILE *f = fopen(file, "r+");
	char *buf = 0, *sect = 0, *p, *rest;
	long size;
	int r = 0;

	if (f) {
		buf = load(f, file, &size);
		fclose(f);
		if (!buf) return -1;
		/* section name with its bracket */
		for (sect = buf; (sect = strstr(sect, section)); sect++)
			if (sect[strlen(section)] == ']') break;
	} else {
		printf("fopen error file:%s\n", file);
	}
	f = fopen(file, sect ? "w+" : "a+");
	if (!f) {
		printf("fwopen %s error\n", file);
		r = -1;
	} else if (!sect) {
		fprintf(f, "[%s]\n%s=%s\n", section, key, value);
	} else {
		rest = section_end(sect);
		p = find_key(sect, rest, key);
		if (p) {
			fwrite(buf, 1, p - buf, f);
			/* fix: without a new line behind the old value it crashed */
			rest = p + strcspn(p, "\n");
			if (!*rest) puts("parameter_end_p is NULL");
			fprintf(f, "%s=%s", key, value);
		} else {
			fwrite(buf, 1, rest - buf, f);
			fprintf(f, "%s=%s\n", key, value);
		}
		fputs(rest, f);
	}
	if (f) fclose(f);
	free(buf);
	return r;
}

int write_profile(const char *file, const char *section, const char *key, const char *value)
{
	int r;

	pthread_mutex_lock(&lock);
	r = put(file, section, key, value);
	pthread_mutex_unlock(&lock);
	return r;
}

#endif
