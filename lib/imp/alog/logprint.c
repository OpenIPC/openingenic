/* SPDX-License-Identifier: MIT */
/*
 * What a log reader needs: decoding entries of the log device, filtering
 * them by tag and level, and formatting them as text.
 */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "alog.h"

#define FIX_SIZE	128

struct tag_rule {
	char *tag;
	unsigned int prio;
	struct tag_rule *next;
};

struct alog_filter {
	unsigned int prio;		/* for tags without a rule */
	struct tag_rule *rules;		/* the newest first */
	enum alog_format format;
};

ALOG_API struct alog_filter *android_log_format_new(void)
{
	struct alog_filter *f = calloc(1, sizeof(*f));

	if (f) {
		f->prio = PRIO_VERBOSE;
		f->format = FORMAT_BRIEF;
	}
	return f;
}

ALOG_API void android_log_format_free(struct alog_filter *f)
{
	struct tag_rule *rule;

	while ((rule = f->rules)) {
		f->rules = rule->next;
		free(rule->tag);	/* the original forgets this one */
		free(rule);
	}
	free(f);
}

ALOG_API void android_log_setPrintFormat(struct alog_filter *f,
					 enum alog_format format)
{
	f->format = format;
}

ALOG_API enum alog_format android_log_formatFromString(const char *name)
{
	static const char *const names[] = {
		[FORMAT_BRIEF] = "brief",
		[FORMAT_PROCESS] = "process",
		[FORMAT_TAG] = "tag",
		[FORMAT_THREAD] = "thread",
		[FORMAT_RAW] = "raw",
		[FORMAT_TIME] = "time",
		[FORMAT_THREADTIME] = "threadtime",
		[FORMAT_LONG] = "long",
	};
	size_t i;

	for (i = FORMAT_BRIEF; i < ARRAY_SIZE(names); i++)
		if (!strcmp(name, names[i]))
			return i;
	return FORMAT_OFF;
}

static unsigned int prio_from_char(char c)
{
	switch (tolower((unsigned char)c)) {
	case '1' ... '7': return c - '0';
	case '8' ... '9': return PRIO_VERBOSE;
	case 'v': return PRIO_VERBOSE;
	case 'd': return PRIO_DEBUG;
	case 'i': return PRIO_INFO;
	case 'w': return PRIO_WARN;
	case 'e': return PRIO_ERROR;
	case 'f': return PRIO_FATAL;
	case 's': return PRIO_SILENT;
	case '*': return PRIO_DEFAULT;
	default: return PRIO_UNKNOWN;
	}
}

static unsigned int prio_for_tag(const struct alog_filter *f, const char *tag)
{
	const struct tag_rule *rule;

	for (rule = f->rules; rule; rule = rule->next) {
		if (!strcmp(tag, rule->tag))
			return rule->prio == PRIO_DEFAULT ? f->prio : rule->prio;
	}
	return f->prio;
}

/* A rule is "tag" or "tag:level". The tag "*" sets the default level. */
ALOG_API int android_log_addFilterRule(struct alog_filter *f, const char *rule)
{
	size_t len = strcspn(rule, ":");
	unsigned int prio = PRIO_DEFAULT;
	struct tag_rule *new;

	if (!len)
		return -1;

	if (rule[len] == ':') {
		prio = prio_from_char(rule[len + 1]);
		if (prio == PRIO_UNKNOWN)
			return -1;
	}

	if (len == 1 && rule[0] == '*') {
		f->prio = prio == PRIO_DEFAULT ? PRIO_DEBUG : prio;
		return 0;
	}

	new = calloc(1, sizeof(*new));
	if (!new)
		return -1;
	new->tag = strndup(rule, len);
	if (!new->tag) {
		free(new);
		return -1;
	}
	new->prio = prio == PRIO_DEFAULT ? PRIO_VERBOSE : prio;
	new->next = f->rules;
	f->rules = new;

	return 0;
}

/* Rules separated by blanks, tabs or commas. Stops at the first bad one. */
ALOG_API int android_log_addFilterString(struct alog_filter *f,
					 const char *rules)
{
	char *copy = strdup(rules);
	char *next = copy;
	char *rule;
	int ret = 0;

	if (!copy)
		return -1;

	while (!ret && (rule = strsep(&next, " \t,"))) {
		if (*rule)
			ret = android_log_addFilterRule(f, rule);
	}

	free(copy);
	return ret;
}

ALOG_API int android_log_shouldPrintLine(struct alog_filter *f,
					 const char *tag, unsigned int prio)
{
	return prio >= prio_for_tag(f, tag);
}

static void copy_header(struct alog_entry *entry,
			const struct logger_entry *buf)
{
	entry->sec = buf->sec;
	entry->nsec = buf->nsec;
	entry->pid = buf->pid;
	entry->tid = buf->tid;
}

/*
 * Decode a text entry. entry points into buf, which is changed when the
 * message has no NUL at its end. Returns 0, or -1 for a malformed entry.
 */
ALOG_API int android_log_processLogBuffer(struct logger_entry *buf,
					  struct alog_entry *entry)
{
	int msg_start;
	int msg_end;
	int i;

	copy_header(entry, buf);

	/* At least the level and two NULs. */
	if (buf->len < 3) {
		fputs("+++ LOG: entry too small\n", stderr);
		return -1;
	}

	for (i = 1; i < buf->len && buf->msg[i]; i++)
		;
	if (i == buf->len) {
		fputs("+++ LOG: malformed log message\n", stderr);
		return -1;
	}
	msg_start = i + 1;

	for (i = msg_start; i < buf->len && buf->msg[i]; i++)
		;
	msg_end = i;
	if (msg_end >= buf->len) {
		msg_end = buf->len - 1;
		buf->msg[msg_end] = '\0';
	}
	/* No message at all. The original reports a length of -1 here. */
	if (msg_start > msg_end)
		msg_start = msg_end;

	entry->prio = buf->msg[0];
	entry->tag = buf->msg + 1;
	entry->message = buf->msg + msg_start;
	entry->message_len = msg_end - msg_start;

	return 0;
}

enum {
	EVENT_INT,
	EVENT_LONG,
	EVENT_STRING,
	EVENT_LIST,
};

struct event_reader {
	const unsigned char *in;
	size_t in_len;
	char *out;
	size_t out_len;
};

static const void *take(struct event_reader *r, size_t len)
{
	const unsigned char *p = r->in;

	if (r->in_len < len)
		return NULL;
	r->in += len;
	r->in_len -= len;
	return p;
}

/* Returns 1 when there is no room. A cut number is not kept. */
static int put_number(struct event_reader *r, long long value)
{
	int n = snprintf(r->out, r->out_len, "%lld", value);

	if ((size_t)n >= r->out_len)
		return 1;
	r->out += n;
	r->out_len -= n;
	return 0;
}

static int put_char(struct event_reader *r, char c)
{
	if (!r->out_len)
		return 1;
	*r->out++ = c;
	r->out_len--;
	return 0;
}

static int put_bytes(struct event_reader *r, const void *p, size_t len)
{
	size_t n = len < r->out_len ? len : r->out_len;
	int cut = r->out_len && len >= r->out_len;

	memcpy(r->out, p, n);
	r->out += n;
	r->out_len -= n;
	return cut;
}

/*
 * Print one value, or a list with all that is in it. Returns 0, 1 when the
 * output is full, or -1 for bad input.
 */
static int print_event(struct event_reader *r)
{
	const unsigned char *type = take(r, 1);
	const void *p;
	int32_t num;
	int64_t num64;
	int count;
	int ret;
	int i;

	if (!type)
		return -1;

	switch (*type) {
	case EVENT_INT:
		p = take(r, sizeof(num));
		if (!p)
			return -1;
		memcpy(&num, p, sizeof(num));
		return put_number(r, num);

	case EVENT_LONG:
		p = take(r, sizeof(num64));
		if (!p)
			return -1;
		memcpy(&num64, p, sizeof(num64));
		return put_number(r, num64);

	case EVENT_STRING:
		p = take(r, sizeof(num));
		if (!p)
			return -1;
		memcpy(&num, p, sizeof(num));
		p = take(r, (uint32_t)num);
		if (!p)
			return -1;
		return put_bytes(r, p, (uint32_t)num);

	case EVENT_LIST:
		p = take(r, 1);
		if (!p)
			return -1;
		count = *(const unsigned char *)p;

		if (put_char(r, '['))
			return 1;
		for (i = 0; i < count; i++) {
			ret = print_event(r);
			if (ret)
				return ret;
			if (i < count - 1 && put_char(r, ','))
				return 1;
		}
		return put_char(r, ']');

	default:
		fprintf(stderr, "Unknown binary event type %d\n", *type);
		return -1;
	}
}

/*
 * Decode an entry of the events log. The message, and the tag when map does
 * not know its number, are written to text. A '!' ends a message that is cut.
 */
ALOG_API int android_log_processBinaryLogBuffer(struct logger_entry *buf,
						struct alog_entry *entry,
						const struct event_tag_map *map,
						char *text, int size)
{
	struct event_reader r;
	int32_t number;
	int ret;
	int n;

	copy_header(entry, buf);
	entry->prio = PRIO_INFO;

	if (buf->len < sizeof(number))
		return -1;
	memcpy(&number, buf->msg, sizeof(number));
	r.in = (unsigned char *)buf->msg + sizeof(number);
	r.in_len = buf->len - sizeof(number);

	entry->tag = map ? android_lookupEventTag(map, number) : NULL;
	if (!entry->tag) {
		n = snprintf(text, size > 0 ? size : 0, "[%d]", number) + 1;
		entry->tag = text;
		text += n;
		size -= n;
	}
	/* The original goes on and writes behind the buffer. */
	if (size <= 0)
		return -1;

	r.out = text;
	r.out_len = size - 1;	/* for the NUL */

	ret = print_event(&r);
	if (ret < 0) {
		fputs("Binary log entry conversion failed\n", stderr);
		return -1;
	}

	if (ret) {
		if (r.out > text)
			r.out[-1] = '!';
		else
			put_char(&r, '!');
	} else {
		if (r.in_len == 1 && *r.in == '\n')
			r.in_len = 0;
		if (r.in_len)
			fprintf(stderr, "Warning: leftover binary log data "
				"(%zu bytes)\n", r.in_len);
	}
	*r.out = '\0';

	entry->message = text;
	entry->message_len = r.out - text;
	return 0;
}

static size_t clamp(int len)
{
	return len < FIX_SIZE ? len : FIX_SIZE - 1;
}

static size_t count_lines(const char *p, size_t len)
{
	size_t lines = 0;
	size_t i;

	for (i = 0; i < len; i++)
		lines += p[i] == '\n';
	if (len && p[len - 1] != '\n')
		lines++;
	return lines;
}

static char *append(char *p, const char *text, size_t len)
{
	memcpy(p, text, len);
	return p + len;
}

/*
 * Returns the formatted entry: in buf when it fits, otherwise in memory that
 * the caller has to free. NULL when there is none.
 */
ALOG_API char *android_log_formatLogLine(struct alog_filter *f, char *buf,
					 size_t size,
					 const struct alog_entry *entry,
					 size_t *out_len)
{
	const char *msg = entry->message;
	const char *end = msg + entry->message_len;
	char prefix[FIX_SIZE] = "";
	char suffix[FIX_SIZE] = "\n";
	time_t sec = entry->sec;
	int msec = entry->nsec / 1000000;
	char date[32];
	struct tm tm;
	size_t plen, slen, lines, need;
	const char *nl;
	char *out;
	char *p;
	char c;

	c = entry->prio >= PRIO_VERBOSE && entry->prio <= PRIO_SILENT ?
		"VDIWEFS"[entry->prio - PRIO_VERBOSE] : '?';

	localtime_r(&sec, &tm);
	strftime(date, sizeof(date), "%m-%d %H:%M:%S", &tm);

	plen = 0;
	slen = 1;
	switch (f->format) {
	case FORMAT_PROCESS:
		plen = snprintf(prefix, FIX_SIZE, "%c(%5d) ", c, entry->pid);
		slen = snprintf(suffix, FIX_SIZE, "  (%s)\n", entry->tag);
		break;
	case FORMAT_TAG:
		plen = snprintf(prefix, FIX_SIZE, "%c/%-8s: ", c, entry->tag);
		break;
	case FORMAT_THREAD:
		plen = snprintf(prefix, FIX_SIZE, "%c(%5d:%5d) ",
				c, entry->pid, entry->tid);
		break;
	case FORMAT_RAW:
		break;
	case FORMAT_TIME:
		plen = snprintf(prefix, FIX_SIZE, "%s.%03d %c/%-8s(%5d): ",
				date, msec, c, entry->tag, entry->pid);
		break;
	case FORMAT_THREADTIME:
		plen = snprintf(prefix, FIX_SIZE, "%s.%03d %5d %5d %c %-8s: ",
				date, msec, entry->pid, entry->tid, c,
				entry->tag);
		break;
	case FORMAT_LONG:
		plen = snprintf(prefix, FIX_SIZE,
				"[ %s.%03d %5d:%5d %c/%-8s ]\n",
				date, msec, entry->pid, entry->tid, c,
				entry->tag);
		strcpy(suffix, "\n\n");
		slen = 2;
		break;
	default:
		plen = snprintf(prefix, FIX_SIZE, "%c/%-8s(%5d): ",
				c, entry->tag, entry->pid);
		break;
	}
	plen = clamp(plen);
	slen = clamp(slen);

	/* The long format has one header for all lines. */
	lines = f->format == FORMAT_LONG ? 1 : count_lines(msg, end - msg);
	need = lines * (plen + slen) + entry->message_len + 1;

	out = need <= size ? buf : malloc(need);
	if (!out)
		return NULL;

	/*
	 * By length, not as strings: strings in binary events can have NULs,
	 * after which the original goes on behind uninitialized bytes.
	 */
	p = out;
	if (f->format == FORMAT_LONG) {
		p = append(p, prefix, plen);
		p = append(p, msg, end - msg);
		p = append(p, suffix, slen);
	} else {
		while (msg < end) {
			nl = memchr(msg, '\n', end - msg);
			if (!nl)
				nl = end;
			p = append(p, prefix, plen);
			p = append(p, msg, nl - msg);
			p = append(p, suffix, slen);
			msg = nl + 1;
		}
	}
	*p = '\0';

	if (out_len)
		*out_len = p - out;
	return out;
}

/* Returns the number of bytes written, 0 when that failed, -1: no memory. */
ALOG_API int android_log_printLogLine(struct alog_filter *f, int fd,
				      const struct alog_entry *entry)
{
	char buf[512];
	size_t len;
	char *line;
	int ret;

	line = android_log_formatLogLine(f, buf, sizeof(buf), entry, &len);
	if (!line)
		return -1;

	do
		ret = write(fd, line, len);
	while (ret < 0 && errno == EINTR);

	if (ret < 0) {
		fprintf(stderr, "+++ LOG: write failed (errno=%d)\n", errno);
		ret = 0;
	} else if ((size_t)ret < len) {
		fprintf(stderr, "+++ LOG: write partial (%d of %d)\n",
			ret, (int)len);
	}

	if (line != buf)
		free(line);
	return ret;
}

/* Self-test of the filter rules. Aborts when one fails. */
ALOG_API void logprint_run_tests(void)
{
	static const struct {
		const char *rules;
		int ret;
		const char *tag;
		unsigned int prio;	/* expected for tag */
	} tests[] = {
		{ "*:i",		 0, "random", PRIO_INFO },
		{ "*",			 0, "random", PRIO_DEBUG },
		{ "*:v",		 0, "random", PRIO_VERBOSE },
		{ "*:i",		 0, "random", PRIO_INFO },
		{ "random",		 0, "random", PRIO_VERBOSE },
		{ "random:v",		 0, "random", PRIO_VERBOSE },
		{ "random:d",		 0, "random", PRIO_DEBUG },
		{ "random:w",		 0, "random", PRIO_WARN },
		{ "crap:*",		 0, "crap",   PRIO_VERBOSE },
		{ "random:z",		-1, "random", PRIO_WARN },
		{ " ",			 0, "random", PRIO_WARN },
		{ "*:s random:d ",	 0, "random", PRIO_DEBUG },
		{ "*:s random:z",	-1, "random", PRIO_DEBUG },
	};
	struct alog_filter *f = android_log_format_new();
	size_t i;

	fputs("running tests\n", stderr);
	for (i = 0; i < ARRAY_SIZE(tests); i++) {
		int ret = android_log_addFilterString(f, tests[i].rules);

		if (ret != tests[i].ret ||
		    prio_for_tag(f, tests[i].tag) != tests[i].prio) {
			fprintf(stderr, "test %zu failed\n", i);
			abort();
		}
	}
	android_log_format_free(f);
	fputs("tests complete\n", stderr);
}
