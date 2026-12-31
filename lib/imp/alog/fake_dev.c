/* SPDX-License-Identifier: MIT */
/*
 * A log device for hosts without one: entries go to stderr as text. Nothing
 * in libalog.so uses it; it is only there for callers of these functions.
 *
 * Environment: ANDROID_LOG_TAGS holds the filter, "tag:level ..." with "*"
 * for the default level. ANDROID_PRINTF_LOG holds the format. With
 * ANDROID_WRAPSIM=1 the functions work on the real device instead.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "alog.h"

#define FAKE_FD_BASE	10000
#define MAX_DEVICES	16
#define MAX_RULES	16
#define TAG_SIZE	16
#define FIX_SIZE	128
#define DEV_DIR_LEN	9	/* "/dev/log/" */

struct tag_rule {
	char tag[TAG_SIZE];
	int min_prio;
};

struct fake_device {
	int is_binary;		/* the events log: nothing is shown */
	int min_prio;
	int format;
	int rule_count;
	struct tag_rule rules[MAX_RULES];
};

static struct fake_device *devices[MAX_DEVICES];
static enum { MODE_UNSET, MODE_FAKE, MODE_REAL } mode;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int parse_level(char c)
{
	switch (c) {
	case 'v': return PRIO_VERBOSE;
	case 'd': return PRIO_DEBUG;
	case 'i': return PRIO_INFO;
	case 'w': return PRIO_WARN;
	case 'e': return PRIO_ERROR;
	case 'f': return PRIO_FATAL;
	case 's': return PRIO_SILENT;
	/*
	 * A digit gives its character code, that is, silence. This is not
	 * what one expects, but the original does the same.
	 */
	case '0' ... '7': return c;
	case '8' ... '9': return PRIO_VERBOSE;
	default: return PRIO_DEFAULT;
	}
}

/* Returns -1 on a syntax error. The rules before it stay in force. */
static int parse_rules(struct fake_device *dev, const char *p)
{
	struct tag_rule rule;
	int len;

	while (*p) {
		while (isspace((unsigned char)*p))
			p++;

		len = 0;
		while (*p && !isspace((unsigned char)*p) && *p != ':') {
			rule.tag[len++] = *p++;
			if (len == TAG_SIZE)
				return -1;
		}
		rule.tag[len] = '\0';

		rule.min_prio = PRIO_VERBOSE;
		if (!strcmp(rule.tag, "*")) {
			rule.tag[0] = '\0';
			rule.min_prio = PRIO_DEBUG;
		}

		if (*p == ':') {
			rule.min_prio = parse_level(*++p);
			/* The original walks past the end after "tag:". */
			if (*p)
				p++;
			if (*p && !isspace((unsigned char)*p))
				return -1;
		}

		if (!rule.tag[0])
			dev->min_prio = rule.min_prio;
		else if (dev->rule_count < MAX_RULES)	/* missing there */
			dev->rules[dev->rule_count++] = rule;
	}

	return 0;
}

/* "tag" to "long" all give the process format, as in the original. */
static int parse_format(const char *name)
{
	static const char *const others[] = {
		"process", "tag", "thread", "raw", "time", "long",
	};
	size_t i;

	if (!name || !strcmp(name, "brief"))
		return FORMAT_BRIEF;
	for (i = 0; i < ARRAY_SIZE(others); i++)
		if (!strcmp(name, others[i]))
			return FORMAT_PROCESS;
	return atoi(name);
}

static int fake_open(const char *path)
{
	struct fake_device *dev;
	const char *env;
	int i;

	for (i = 0; i < MAX_DEVICES && devices[i]; i++)
		;
	if (i == MAX_DEVICES) {
		errno = ENFILE;
		return -1;
	}

	dev = calloc(1, sizeof(*dev));
	if (!dev)
		return -1;
	devices[i] = dev;

	dev->is_binary = strlen(path) > DEV_DIR_LEN &&
			 !strcmp(path + DEV_DIR_LEN, "events");
	dev->min_prio = PRIO_INFO;

	env = getenv("ANDROID_LOG_TAGS");
	if (!env || !parse_rules(dev, env))
		dev->format = parse_format(getenv("ANDROID_PRINTF_LOG"));

	return FAKE_FD_BASE + i;
}

static struct fake_device *find_device(int fd)
{
	unsigned int i = fd - FAKE_FD_BASE;

	return i < MAX_DEVICES ? devices[i] : NULL;
}

static int fake_close(int fd)
{
	struct fake_device *dev = find_device(fd);

	if (dev) {
		devices[fd - FAKE_FD_BASE] = NULL;
		free(dev);
	}
	return 0;
}

/* Returns what was written, or -1 when a write failed. */
static ssize_t write_all(int fd, const struct iovec *vec, int count)
{
	ssize_t total = 0;
	ssize_t n;
	int i;

	for (i = 0; i < count; i++) {
		n = write(fd, vec[i].iov_base, vec[i].iov_len);
		if (n < 0)
			return n;
		total += n;
		if ((size_t)n != vec[i].iov_len)
			break;
	}

	return total;
}

/* A cut text must not count with its full length. */
static int clamp(int len)
{
	return len < FIX_SIZE ? len : FIX_SIZE - 1;
}

struct line_fix {
	char prefix[FIX_SIZE];
	char suffix[FIX_SIZE];
	int prefix_len;
	int suffix_len;
};

static void make_fix(struct line_fix *fix, int format, int prio,
		     const char *tag)
{
	int pid = getpid();
	time_t now = time(NULL);
	struct tm tm;
	char date[32];
	int plen, slen;
	char c;

	c = prio >= PRIO_VERBOSE && prio <= PRIO_FATAL ?
		"VDIWEA"[prio - PRIO_VERBOSE] : '?';

	localtime_r(&now, &tm);
	strftime(date, sizeof(date), "%m-%d %H:%M:%S", &tm);

	slen = 1;
	strcpy(fix->suffix, "\n");

	switch (format) {
	case FORMAT_PROCESS:
		plen = snprintf(fix->prefix, FIX_SIZE, "%c(%5d) ", c, pid);
		slen = snprintf(fix->suffix, FIX_SIZE, "  (%s)\n", tag);
		break;
	case FORMAT_TAG:
		plen = snprintf(fix->prefix, FIX_SIZE, "%c/%-8s: ", c, tag);
		break;
	case FORMAT_THREAD:
		plen = snprintf(fix->prefix, FIX_SIZE, "%c(%5d:%5d) ",
				c, pid, pid);
		break;
	case FORMAT_RAW:
		fix->prefix[0] = '\0';
		plen = 0;
		break;
	case FORMAT_TIME:
		plen = snprintf(fix->prefix, FIX_SIZE, "%s %-8s\n\t",
				date, tag);
		break;
	case FORMAT_THREADTIME:
		plen = snprintf(fix->prefix, FIX_SIZE, "%s %5d %5d %c %-8s \n\t",
				date, pid, pid, c, tag);
		break;
	case FORMAT_LONG:
		plen = snprintf(fix->prefix, FIX_SIZE,
				"[ %s %5d:%5d %c/%-8s ]\n",
				date, pid, pid, c, tag);
		strcpy(fix->suffix, "\n\n");
		slen = 2;
		break;
	default:
		plen = snprintf(fix->prefix, FIX_SIZE, "%c/%-8s(%5d): ",
				c, tag, pid);
		break;
	}

	fix->prefix_len = clamp(plen);
	fix->suffix_len = clamp(slen);
}

/* Length of msg when every line of it gets the prefix and the suffix. */
static size_t fixed_len(const struct line_fix *fix, const char *msg)
{
	size_t total = 0;
	size_t len;

	while (*msg) {
		len = strcspn(msg, "\n");
		total += fix->prefix_len + len + fix->suffix_len;
		msg += len;
		msg += *msg == '\n';
	}

	return total;
}

/* Stops at a short write. Returns what was written, or -1. */
static ssize_t write_lines(const struct line_fix *fix, const char *msg)
{
	ssize_t total = 0;
	ssize_t n;
	size_t len, want;
	struct iovec vec[3];
	int count;

	while (*msg) {
		len = strcspn(msg, "\n");
		want = fix->prefix_len + len + fix->suffix_len;

		count = 0;
		if (fix->prefix_len) {
			vec[count].iov_base = (void *)fix->prefix;
			vec[count++].iov_len = fix->prefix_len;
		}
		if (len) {
			vec[count].iov_base = (void *)msg;
			vec[count++].iov_len = len;
		}
		vec[count].iov_base = (void *)fix->suffix;
		vec[count++].iov_len = fix->suffix_len;

		n = write_all(fileno(stderr), vec, count);
		if (n < 0)
			return n;
		total += n;
		if ((size_t)n != want)
			break;

		msg += len;
		msg += *msg == '\n';
	}

	return total;
}

static void show_log(int format, int prio, const char *tag, const char *msg)
{
	struct line_fix fix;
	size_t expected;
	ssize_t n;

	make_fix(&fix, format, prio, tag);
	expected = fixed_len(&fix, msg);

	do
		n = write_lines(&fix, msg);
	while (n < 0 && errno == EINTR);

	if (n < 0)
		fprintf(stderr, "+++ LOG: write failed (errno=%d)\n", errno);
	else if ((size_t)n != expected)
		fprintf(stderr, "+++ LOG: write partial (%d of %d)\n",
			(int)n, (int)expected);
}

static ssize_t fake_writev(int fd, const struct iovec *vec, int count)
{
	const struct fake_device *dev = find_device(fd);
	const char *tag;
	ssize_t total = 0;
	int min_prio;
	int prio;
	int i;

	if (!dev) {
		errno = EBADF;
		return -1;
	}

	if (!dev->is_binary) {
		if (count != 3)
			return -1;

		prio = *(const signed char *)vec[0].iov_base;
		tag = vec[1].iov_base;

		min_prio = dev->min_prio;
		for (i = 0; i < dev->rule_count; i++) {
			if (!strcmp(dev->rules[i].tag, tag)) {
				min_prio = dev->rules[i].min_prio;
				break;
			}
		}
		if (prio >= min_prio)
			show_log(dev->format, prio, tag, vec[2].iov_base);
	}

	/* The original adds up three parts even when there are only two. */
	for (i = 0; i < count; i++)
		total += vec[i].iov_len;
	return total;
}

ALOG_API int fakeLogOpen(const char *path, int flags)
{
	const char *env;
	int fd;

	pthread_mutex_lock(&lock);
	if (mode == MODE_UNSET) {
		env = getenv("ANDROID_WRAPSIM");
		mode = env && !strcmp(env, "1") ? MODE_REAL : MODE_FAKE;
	}
	fd = mode == MODE_REAL ? open(path, flags) : fake_open(path);
	pthread_mutex_unlock(&lock);

	return fd;
}

/* Before the first fakeLogOpen() the original calls a null pointer here. */
ALOG_API int fakeLogClose(int fd)
{
	int ret;

	pthread_mutex_lock(&lock);
	ret = mode == MODE_REAL ? close(fd) : fake_close(fd);
	pthread_mutex_unlock(&lock);

	return ret;
}

ALOG_API ssize_t fakeLogWritev(int fd, const struct iovec *vec, int count)
{
	ssize_t ret;

	pthread_mutex_lock(&lock);
	ret = mode == MODE_REAL ? write_all(fd, vec, count) :
				  fake_writev(fd, vec, count);
	pthread_mutex_unlock(&lock);

	return ret;
}
