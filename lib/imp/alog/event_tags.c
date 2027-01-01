/* SPDX-License-Identifier: MIT */
/*
 * The event tag file: numbers and names of binary log events. Every line is
 * "<number> <name> [description]", empty, or a comment that starts with '#'.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../common/map.h"
#include "alog.h"

#define OUT_TAG	"EventTagMap"

struct event_tag {
	unsigned int number;
	char *name;		/* in the mapped file */
};

struct event_tag_map {
	char *text;		/* private mapping of the file */
	size_t size;
	struct event_tag *tags;	/* sorted by number */
	int count;
};

static int is_digit(char c)
{
	return c >= '0' && c <= '9';
}

static int is_blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

static int is_name_char(char c)
{
	return is_digit(c) || c == '_' ||
	       (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int compare_tags(const void *a, const void *b)
{
	unsigned int x = ((const struct event_tag *)a)->number;
	unsigned int y = ((const struct event_tag *)b)->number;

	return x < y ? -1 : x > y;
}

/* Number of lines whose first character other than a blank is a digit. */
static int count_tags(const char *p, const char *end)
{
	int line_start = 1;
	int count = 0;

	for (; p < end; p++) {
		if (*p == '\n') {
			line_start = 1;
		} else if (line_start && !is_blank(*p)) {
			count += is_digit(*p);
			line_start = 0;
		}
	}

	return count;
}

/*
 * Parse one line from its number on and terminate the name. The caller made
 * sure that end[-1] is a newline. Returns the end of the line, or NULL.
 */
static char *parse_tag(struct event_tag *tag, char *p, char *end, int line)
{
	char *name_end;

	tag->number = strtoul(p, NULL, 10);
	while (is_digit(*p))
		p++;

	/* The one character after the number is not looked at. */
	do
		p++;
	while (p < end && is_blank(*p));

	if (p < end && *p == '\n') {
		fprintf(stderr, "%s: missing tag string on line %d\n",
			OUT_TAG, line);
		return NULL;
	}

	/*
	 * p == end: the number is the last thing in the file. The original
	 * looks at what is behind it, mostly zeros, and gives this message.
	 */
	tag->name = p;
	if (p < end) {
		do
			p++;
		while (is_name_char(*p));
	}
	if (p == end || (*p != '\n' && !is_blank(*p))) {
		fprintf(stderr, "%s: invalid tag chars on line %d\n",
			OUT_TAG, line);
		return NULL;
	}

	name_end = p;
	while (*p != '\n')
		p++;
	*name_end = '\0';

	return p;
}

static int parse_tags(struct event_tag_map *map)
{
	char *p = map->text;
	char *end = p + map->size;
	int line = 1;
	int count = 0;

	while (p < end) {
		if (*p == '\n') {
			line++;
			p++;
		} else if (*p == '#') {
			while (*p != '\n')
				p++;
		} else if (is_digit(*p)) {
			if (count >= map->count) {
				fprintf(stderr,
					"%s: more tags than expected (%d)\n",
					OUT_TAG, count);
				return -1;
			}
			p = parse_tag(&map->tags[count], p, end, line);
			if (!p)
				return -1;
			/* p may now be on the NUL that replaced the newline. */
			line++;
			p++;
			count++;
		} else if (is_blank(*p)) {
			p++;
		} else {
			fprintf(stderr, "%s: unexpected chars (0x%02x) in tag "
				"number on line %d\n", OUT_TAG, *p, line);
			return -1;
		}
	}

	if (count != map->count) {
		fprintf(stderr, "%s: parsed %d tags, expected %d\n",
			OUT_TAG, count, map->count);
		return -1;
	}

	return 0;
}

static int sort_tags(struct event_tag_map *map)
{
	const struct event_tag *t;
	int i;

	qsort(map->tags, map->count, sizeof(*map->tags), compare_tags);

	for (i = 1; i < map->count; i++) {
		t = &map->tags[i];
		if (t[0].number == t[-1].number) {
			fprintf(stderr, "%s: duplicate tag entries "
				"(%d:%s and %d:%s)\n", OUT_TAG,
				t[0].number, t[0].name, t[-1].number, t[-1].name);
			return -1;
		}
	}

	return 0;
}

static int read_tags(struct event_tag_map *map, int fd, const char *path)
{
	off_t size = lseek(fd, 0, SEEK_END);

	lseek(fd, 0, SEEK_SET);
	if (size < 0) {
		fprintf(stderr, "%s: unable to seek map '%s'\n", OUT_TAG, path);
		return -1;
	}

	map->text = map_file(size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	if (map->text == MAP_FAILED) {
		map->text = NULL;
		fprintf(stderr, "%s: mmap(%s) failed: %s\n",
			OUT_TAG, path, strerror(errno));
		return -1;
	}
	map->size = size;

	map->count = count_tags(map->text, map->text + size);
	map->tags = calloc(map->count ? map->count : 1, sizeof(*map->tags));
	if (!map->tags)
		return -1;

	if (map->text[size - 1] != '\n') {
		fprintf(stderr, "%s: map file missing EOL on last line\n",
			OUT_TAG);
	} else if (!parse_tags(map)) {
		return sort_tags(map);
	}

	fprintf(stderr, "%s: file parse failed\n", OUT_TAG);
	return -1;
}

ALOG_API struct event_tag_map *android_openEventTagMap(const char *path)
{
	struct event_tag_map *map;
	int fd;

	map = calloc(1, sizeof(*map));
	if (!map)
		return NULL;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "%s: unable to open map '%s': %s\n",
			OUT_TAG, path, strerror(errno));
		free(map);
		return NULL;
	}

	if (read_tags(map, fd, path)) {
		android_closeEventTagMap(map);
		map = NULL;
	}

	/* The original leaves fd open when all went well. */
	close(fd);
	return map;
}

ALOG_API void android_closeEventTagMap(struct event_tag_map *map)
{
	if (!map)
		return;

	if (map->text)
		munmap(map->text, map->size);
	free(map->tags);	/* the original forgets this one */
	free(map);
}

ALOG_API const char *android_lookupEventTag(const struct event_tag_map *map,
					    int tag)
{
	struct event_tag key = { .number = tag };
	const struct event_tag *t;

	t = bsearch(&key, map->tags, map->count, sizeof(key), compare_tags);
	return t ? t->name : NULL;
}
