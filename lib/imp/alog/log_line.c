/* SPDX-License-Identifier: MIT */
/*
 * imp_log_fun() and its parts: a line is put together in a buffer and then
 * goes to standard output, to a file or to the log device.
 */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#ifdef SOC_T41
#include <fcntl.h>
#include <sys/ioctl.h>
#endif

#include <imp/imp_log.h>
#include "alog.h"

#define LINE_SIZE	1000
#define PATH_SIZE	100

/*
 * One line per thread. The original has a single one for the process and no
 * lock: lines of two threads mix, and the length can point past the end.
 */
static __thread struct {
	char text[LINE_SIZE];
	int len;
} line_buf;

static int log_level = IMP_LOG_LEVEL_DEBUG;
static int log_option;
static char log_path[PATH_SIZE] = "timp.log";
static FILE *log_file;
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;

ALOG_API int imp_get_log_level(void)
{
	return log_level;
}

ALOG_API void imp_set_log_level(int level)
{
	log_level = level;
}

ALOG_API int IMP_Log_Get_Option(void)
{
	return log_option;
}

ALOG_API void IMP_Log_Set_Option(int op)
{
	log_option = op;
}

/* No effect after the first line to the file: the file stays open. */
ALOG_API void imp_set_log_file(const char *path)
{
	size_t len = strlen(path);

	if (len >= PATH_SIZE) {
		puts("ERROR: file name too long!");
		return;
	}
	pthread_mutex_lock(&file_lock);
	memcpy(log_path, path, len + 1);
	pthread_mutex_unlock(&file_lock);
}

ALOG_API char *imp_get_log_file(void)
{
	return log_path;
}

/*
 * Append to the line. When the text does not fit, it is cut, len ends up
 * beyond LINE_SIZE and nothing more is added until the line is out.
 */
static void append_vl(const char *fmt, va_list ap)
{
	int room = LINE_SIZE - line_buf.len;
	int n;

	if (room <= 0) {
		puts("ERROR: imp buf too small!");
		return;
	}

	n = vsnprintf(line_buf.text + line_buf.len, room, fmt, ap);
	if (n <= 0)
		puts("ERROR: vsnprintf!");
	else if (n == room)
		puts("ERROR: imp buf too small!");
	else
		line_buf.len += n;
}

ALOG_API void imp_log_format_info_vl(const char *fmt, va_list ap)
{
	append_vl(fmt, ap);
}

ALOG_API void imp_log_format_info(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	append_vl(fmt, ap);
	va_end(ap);
}

/* imp_log_fun() does not call this: it ignores the time and PID options. */
ALOG_API void imp_log_format_option(int op)
{
	struct timeval tv;

	if (op & IMP_LOG_OP_USTIME) {
		gettimeofday(&tv, NULL);
		imp_log_format_info("[%.6f]", tv.tv_usec / 1000000.0 + tv.tv_sec);
	}
	if (op & IMP_LOG_OP_PID)
		imp_log_format_info("[%d]", getpid());
}

ALOG_API void imp_log_print_buf(void)
{
	fputs(line_buf.text, stdout);
	line_buf.len = 0;
}

ALOG_API void imp_log_buf(void)
{
	FILE *f;

	pthread_mutex_lock(&file_lock);
	if (!log_file)
		log_file = fopen(log_path, "a+");
	f = log_file;
	pthread_mutex_unlock(&file_lock);

	if (f)
		fputs(line_buf.text, f);
	else
		puts("ERROR: _buf_log log file open error!");
	/* Also after an error, or the next line starts with this one. */
	line_buf.len = 0;
}

ALOG_API void imp_log_to_logcat(int le, const char *tag)
{
	__android_log_write(le, tag, line_buf.text);
	line_buf.len = 0;
}

#ifdef SOC_T41
#define LOGGER_GET_PRIORITY	_IOWR(0xae, 8, int)

/* On T41 the log driver holds the level, not imp_set_log_level(). */
ALOG_API int priority_control(void)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static int opened;
	static int fd;
	int level = 0;

	pthread_mutex_lock(&lock);
	if (!opened) {
		fd = open(ALOG_DEVICE, O_WRONLY);
		opened = 1;
	}
	pthread_mutex_unlock(&lock);

	if (ioctl(fd, LOGGER_GET_PRIORITY, &level) < 0)
		return IMP_LOG_LEVEL_DEBUG;
	return level;
}
#else
static int priority_control(void)
{
	return log_level;
}
#endif

static void log_line(int le, int op, int out, const char *tag,
		     const char *file, int line, const char *func,
		     const char *fmt, va_list ap)
{
	if (op & IMP_LOG_OP_FILE)
		imp_log_format_info("[%s]:", file);
	if (op & IMP_LOG_OP_LINE)
		imp_log_format_info("[%d]", line);
	if (op & IMP_LOG_OP_FUNC)
		imp_log_format_info("[%s]", func);
	append_vl(fmt, ap);

	switch (out) {
	case IMP_LOG_OUT_STDOUT:
		imp_log_print_buf();
		break;
	case IMP_LOG_OUT_LOCAL_FILE:
		imp_log_buf();
		break;
	default:
		imp_log_to_logcat(le, tag);
		break;
	}
}

ALOG_API void imp_log_fun(int le, int op, int out, const char *tag,
			  const char *file, int line, const char *func,
			  const char *fmt, ...)
{
	va_list ap;

	if (le < priority_control())
		return;

	va_start(ap, fmt);
	log_line(le, op, out, tag, file, line, func, fmt, ap);
	va_end(ap);
}

/* This one uses imp_set_log_level() on every SoC. */
ALOG_API void imp_log_fun_vl(int le, int op, int out, const char *tag,
			     const char *file, int line, const char *func,
			     const char *fmt, va_list ap)
{
	if (le < log_level)
		return;

	log_line(le, op, out, tag, file, line, func, fmt, ap);
}
