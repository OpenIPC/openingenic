/* SPDX-License-Identifier: MIT */
/*
 * Everything libalog.so exports besides include/imp/imp_log.h.
 *
 * The names and the binary interface are those of the Android log library,
 * which the original contains. The code behind them is our own.
 */
#ifndef ALOG_H
#define ALOG_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/uio.h>

#define ALOG_API	__attribute__((visibility("default")))
#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))

#define ALOG_DEVICE	"/dev/log_main"

/* The same values as IMP_LOG_LEVEL_*. */
enum alog_prio {
	PRIO_UNKNOWN,
	PRIO_DEFAULT,		/* only in filter rules */
	PRIO_VERBOSE,
	PRIO_DEBUG,
	PRIO_INFO,
	PRIO_WARN,
	PRIO_ERROR,
	PRIO_FATAL,
	PRIO_SILENT,		/* only in filter rules */
};

enum alog_id {
	LOG_ID_MAIN,
	LOG_ID_RADIO,
	LOG_ID_EVENTS,
	LOG_ID_SYSTEM,
	LOG_ID_COUNT
};

enum alog_format {
	FORMAT_OFF,
	FORMAT_BRIEF,
	FORMAT_PROCESS,
	FORMAT_TAG,
	FORMAT_THREAD,
	FORMAT_RAW,
	FORMAT_TIME,
	FORMAT_THREADTIME,
	FORMAT_LONG,
};

/* What the logger driver returns for one read(). */
struct logger_entry {
	uint16_t len;		/* of msg */
	uint16_t pad;
	int32_t pid;
	int32_t tid;
	int32_t sec;
	int32_t nsec;
	char msg[];		/* text: prio, tag, NUL, message, NUL */
};

/*
 * One decoded entry. Callers allocate it: the time stays 32 bits wide, as in
 * the original, whatever the time_t of the C library is.
 */
struct alog_entry {
	int32_t sec;
	int32_t nsec;
	int32_t prio;
	int32_t pid;
	int32_t tid;
	const char *tag;
	size_t message_len;
	const char *message;
};

struct alog_filter;
struct event_tag_map;

/* log_write.c */
int __android_log_dev_available(void);
int __android_log_write(int prio, const char *tag, const char *msg);
int __android_log_buf_write(int id, int prio, const char *tag, const char *msg);
int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap);
int __android_log_print(int prio, const char *tag, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
int __android_log_buf_print(int id, int prio, const char *tag,
			    const char *fmt, ...)
	__attribute__((format(printf, 4, 5)));
void __android_log_assert(const char *cond, const char *tag,
			  const char *fmt, ...)
	__attribute__((noreturn, format(printf, 3, 4)));
int __android_log_bwrite(int32_t tag, const void *payload, size_t len);
int __android_log_btwrite(int32_t tag, char type, const void *payload,
			  size_t len);

/* log_line.c */
int imp_get_log_level(void);
void imp_set_log_level(int level);
void imp_set_log_file(const char *path);
char *imp_get_log_file(void);
void imp_log_format_option(int op);
void imp_log_format_info(const char *fmt, ...)
	__attribute__((format(printf, 1, 2)));
void imp_log_format_info_vl(const char *fmt, va_list ap);
void imp_log_print_buf(void);
void imp_log_buf(void);
void imp_log_to_logcat(int le, const char *tag);
void imp_log_fun_vl(int le, int op, int out, const char *tag, const char *file,
		    int line, const char *func, const char *fmt, va_list ap);
#ifdef SOC_T41
int priority_control(void);
#endif

/* fake_dev.c */
int fakeLogOpen(const char *path, int flags);
int fakeLogClose(int fd);
ssize_t fakeLogWritev(int fd, const struct iovec *vec, int count);

/* event_tags.c */
struct event_tag_map *android_openEventTagMap(const char *path);
void android_closeEventTagMap(struct event_tag_map *map);
const char *android_lookupEventTag(const struct event_tag_map *map, int tag);

/* logprint.c */
struct alog_filter *android_log_format_new(void);
void android_log_format_free(struct alog_filter *f);
void android_log_setPrintFormat(struct alog_filter *f, enum alog_format format);
enum alog_format android_log_formatFromString(const char *name);
int android_log_addFilterRule(struct alog_filter *f, const char *rule);
int android_log_addFilterString(struct alog_filter *f, const char *rules);
int android_log_shouldPrintLine(struct alog_filter *f, const char *tag,
				unsigned int prio);
int android_log_processLogBuffer(struct logger_entry *buf,
				 struct alog_entry *entry);
int android_log_processBinaryLogBuffer(struct logger_entry *buf,
				       struct alog_entry *entry,
				       const struct event_tag_map *map,
				       char *text, int size);
char *android_log_formatLogLine(struct alog_filter *f, char *buf, size_t size,
				const struct alog_entry *entry, size_t *len);
int android_log_printLogLine(struct alog_filter *f, int fd,
			     const struct alog_entry *entry);
void logprint_run_tests(void);

#endif /* ALOG_H */
