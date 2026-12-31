/* SPDX-License-Identifier: MIT */
/*
 * Writing to the log device.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "alog.h"

#define MSG_SIZE	1024

static pthread_once_t open_once = PTHREAD_ONCE_INIT;
static int log_fd = -1;

static void open_device(void)
{
	log_fd = open(ALOG_DEVICE, O_WRONLY);
}

/*
 * All log IDs share the one device. It is opened once: when that fails, the
 * log stays off for the life of the process.
 */
static int write_entry(unsigned int id, const struct iovec *vec, int count)
{
	int ret;

	pthread_once(&open_once, open_device);
	if (log_fd < 0)
		return -1;
	if (id >= LOG_ID_COUNT)
		return EBADF;	/* positive, as in the original */

	do
		ret = writev(log_fd, vec, count);
	while (ret < 0 && errno == EINTR);

	return ret;
}

ALOG_API int __android_log_dev_available(void)
{
	static int state;	/* 0: not known, 1: no, 2: yes */

	if (!state)
		state = access(ALOG_DEVICE, W_OK) ? 1 : 2;

	return state == 2;
}

/* Tags of the Android telephony code always go to the radio log. */
static int is_radio_tag(const char *tag)
{
	static const char *const radio_tags[] = {
		"HTC_RIL", "AT", "GSM", "STK", "CDMA", "PHONE", "SMS",
	};
	size_t i;

	if (!strncmp(tag, "RIL", 3))
		return 1;
	for (i = 0; i < ARRAY_SIZE(radio_tags); i++)
		if (!strcmp(tag, radio_tags[i]))
			return 1;
	return 0;
}

ALOG_API int __android_log_buf_write(int id, int prio, const char *tag,
				     const char *msg)
{
	unsigned char prio_byte = prio;
	struct iovec vec[3];

	if (!tag)
		tag = "";
	if (is_radio_tag(tag))
		id = LOG_ID_RADIO;

	vec[0].iov_base = &prio_byte;
	vec[0].iov_len = 1;
	vec[1].iov_base = (void *)tag;
	vec[1].iov_len = strlen(tag) + 1;
	vec[2].iov_base = (void *)msg;
	vec[2].iov_len = strlen(msg) + 1;

	return write_entry(id, vec, 3);
}

ALOG_API int __android_log_write(int prio, const char *tag, const char *msg)
{
	return __android_log_buf_write(LOG_ID_MAIN, prio, tag, msg);
}

ALOG_API int __android_log_vprint(int prio, const char *tag, const char *fmt,
				  va_list ap)
{
	char msg[MSG_SIZE];

	vsnprintf(msg, sizeof(msg), fmt, ap);
	return __android_log_write(prio, tag, msg);
}

ALOG_API int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = __android_log_vprint(prio, tag, fmt, ap);
	va_end(ap);

	return ret;
}

ALOG_API int __android_log_buf_print(int id, int prio, const char *tag,
				     const char *fmt, ...)
{
	char msg[MSG_SIZE];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	return __android_log_buf_write(id, prio, tag, msg);
}

ALOG_API void __android_log_assert(const char *cond, const char *tag,
				   const char *fmt, ...)
{
	char msg[MSG_SIZE];
	va_list ap;

	if (fmt) {
		va_start(ap, fmt);
		vsnprintf(msg, sizeof(msg), fmt, ap);
		va_end(ap);
	} else if (cond) {
		snprintf(msg, sizeof(msg), "Assertion failed: %s", cond);
	} else {
		strcpy(msg, "Unspecified assertion failed");
	}

	__android_log_write(PRIO_FATAL, tag, msg);
	__builtin_trap();
}

ALOG_API int __android_log_bwrite(int32_t tag, const void *payload, size_t len)
{
	struct iovec vec[2] = {
		{ &tag, sizeof(tag) },
		{ (void *)payload, len },
	};

	return write_entry(LOG_ID_EVENTS, vec, 2);
}

ALOG_API int __android_log_btwrite(int32_t tag, char type, const void *payload,
				   size_t len)
{
	struct iovec vec[3] = {
		{ &tag, sizeof(tag) },
		{ &type, sizeof(type) },
		{ (void *)payload, len },
	};

	return write_entry(LOG_ID_EVENTS, vec, 3);
}
