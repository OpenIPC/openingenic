/* SPDX-License-Identifier: MIT */
/*
 * Device identity, RTC, alarm and power control.
 */
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <unistd.h>

#include <sysutils/su_base.h>
#include "../common/map.h"
#include "sysutils.h"

#define TAG		"base"
#define RTC_DEVICE	"/dev/rtc0"
#define POWER_STATE	"/sys/power/state"

#define err(...)	su_log(TAG, IMP_LOG_LEVEL_ERROR, __VA_ARGS__)

/* The ABI of the RTC driver. */
struct rtc_time {
	int sec;
	int min;
	int hour;
	int mday;
	int mon;	/* from 0 */
	int year;	/* from 1900 */
	int wday;
	int yday;
	int isdst;
};

#define RTC_AIE_ON	_IO('p', 0x01)
#define RTC_AIE_OFF	_IO('p', 0x02)
#define RTC_ALM_SET	_IOW('p', 0x07, struct rtc_time)
#define RTC_ALM_READ	_IOR('p', 0x08, struct rtc_time)
#define RTC_RD_TIME	_IOR('p', 0x09, struct rtc_time)
#define RTC_SET_TIME	_IOW('p', 0x0a, struct rtc_time)

/* The model is what the first line of cpuinfo says after its colon. */
SU_API int SU_Base_GetModelNumber(SUModelNum *modelNum)
{
	char line[128];
	char *p = NULL;
	FILE *f;

	f = fopen("/proc/cpuinfo", "r");
	if (!f) {
		err("Get Model Number Error\n");
		return -1;
	}
	if (fgets(line, sizeof(line), f))
		p = strchr(line, ':');
	fclose(f);

	/* The original does not check for the colon, nor the length. */
	if (!p) {
		err("fgets Model Number Error\n");
		return -1;
	}

	p++;
	if (*p)
		p++;
	snprintf(modelNum->chr, sizeof(modelNum->chr), "%.*s",
		 (int)strcspn(p, "\n"), p);
	return 0;
}

SU_API int SU_Base_GetVersion(SUVersion *version)
{
	if (!version)
		return -1;

	strcpy(version->chr, "SYSUTILS-" SU_VERSION);
	return 0;
}

#ifdef HAVE_EFUSE_PROC

#define EFUSE_CHIP_ID	"/proc/jz/efuse/efuse_chip_id"

/* Four hexadecimal digits of checksum, then the 32 digits of the ID. */
SU_API int SU_Base_GetDevID(SUDevID *devID)
{
	unsigned int id[4] = { 0 };
	char hex[DEVICE_ID_LEN + 1];
	char line[128];
	unsigned int sum;
	FILE *f;
	int i;

	f = fopen(EFUSE_CHIP_ID, "r");
	if (f) {
		if (fgets(line, sizeof(line), f))
			sscanf(line, "%*[^:]: %08x-%08x-%08x-%08x",
			       &id[0], &id[1], &id[2], &id[3]);
		fclose(f);
	}

	/* No file, as with OpenIPC's kernels, or nothing in it. */
	if (!(id[0] | id[1] | id[2] | id[3]) && read_efuse_id(id)) {
		err(f ? "Get Device ID failed\n" :
			"Get Dev ID, open " EFUSE_CHIP_ID " failed\n");
		return -1;
	}
	snprintf(hex, sizeof(hex), "%08x%08x%08x%08x",
		 id[0], id[1], id[2], id[3]);

	/*
	 * Every group of four digits counts as a decimal number up to its
	 * first letter, and so does the magic: 53.
	 */
	sum = 53;
	for (i = 0; i < DEVICE_ID_LEN; i += 4) {
		unsigned int group = 0;
		int j;

		for (j = i; j < i + 4 && hex[j] <= '9'; j++)
			group = group * 10 + hex[j] - '0';
		sum ^= group;
	}

	sprintf(devID->chr, "%04x%s", sum, hex);
	return 0;
}

#else

#define EFUSE_CHIP_ID	0x13540200

static int read_register(unsigned int addr, unsigned int *val)
{
	unsigned int page = getpagesize();
	unsigned int offset = addr & (page - 1);
	void *map;
	int fd;

	/* O_DSYNC (O_SYNC to the original's C library): not cached. */
	fd = open("/dev/mem", O_RDONLY | O_DSYNC);
	if (fd < 0) {
		su_log_as("regrw", TAG, IMP_LOG_LEVEL_ERROR,
			  "open /dev/mem failed\n");
		return -1;
	}

	map = map_file(page, PROT_READ, MAP_SHARED, fd, addr - offset);
	if (map == MAP_FAILED) {
		su_log_as("regrw", TAG, IMP_LOG_LEVEL_ERROR, "mmap failed\n");
		close(fd);
		return -1;
	}

	*val = *(volatile unsigned int *)((char *)map + offset);

	if (munmap(map, page))
		su_log_as("regrw", TAG, IMP_LOG_LEVEL_ERROR, "munmap failed\n");
	close(fd);
	return 0;
}

/* The first three ID registers as 24 hexadecimal digits, low byte first. */
SU_API int SU_Base_GetDevID(SUDevID *devID)
{
	unsigned int val;
	int i;

	/*
	 * The original appends to what is in the buffer, and overruns it in
	 * the end. It also does so with sprintf(buf, "%s%s", buf, ...), which
	 * works with uClibc, but with musl leaves only the last register.
	 */
	devID->chr[0] = '\0';

	for (i = 0; i < 3; i++) {
		if (read_register(EFUSE_CHIP_ID + 4 * i, &val)) {
			err("%s(): failed\n", __func__);
			return -1;
		}
		sprintf(devID->chr + 8 * i, "%08x", __builtin_bswap32(val));
	}

	return 0;
}

#endif /* HAVE_EFUSE_PROC */

/* BusyBox init powers off on SIGUSR2 and restarts on SIGTERM. */
SU_API int SU_Base_Shutdown(void)
{
	sync();
	kill(1, SIGUSR2);
	return 0;
}

SU_API int SU_Base_Reboot(void)
{
	sync();
	kill(1, SIGTERM);
	return 0;
}

SU_API int SU_Base_Suspend(void)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	int ret = -1;
	int fd;

#ifdef SOC_T41
	sync();
	fflush(stdout);
#endif

	pthread_mutex_lock(&lock);
	fd = open(POWER_STATE, O_RDWR);
	if (fd < 0) {
		err("when open %s\n", POWER_STATE);
	} else {
		if (write(fd, "mem", 3) == 3)
			ret = 0;
		else
			err("Error when suspend\n");
		close(fd);
	}
	pthread_mutex_unlock(&lock);

	return ret;
}

/* func is the caller, for the log. */
static int rtc_open(const char *func, int flags)
{
	int fd = open(RTC_DEVICE, flags);

	if (fd < 0)
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR,
			  "open rtc node fail: %s\n", strerror(errno));
	return fd;
}

/* One ioctl on the RTC. what is its name in the log, not always the true one. */
static int rtc_call(const char *func, const char *what, unsigned long cmd,
		    void *arg)
{
	int fd = rtc_open(func, O_RDONLY);
	int ret;

	if (fd < 0)
		return -1;

	ret = ioctl(fd, cmd, arg);
	if (ret < 0)
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR,
			  "IOCTL %s fail \n", what);
	close(fd);
	return ret;
}

static int rtc_read(const char *func, unsigned long cmd, SUTime *time)
{
	struct rtc_time tm;
	int ret;

	if (!time)
		return -1;

	ret = rtc_call(func, "RTC_ALM_READ", cmd, &tm);
	if (ret < 0)
		return -1;

	time->sec = tm.sec;
	time->min = tm.min;
	time->hour = tm.hour;
	time->mday = tm.mday;
	time->mon = tm.mon + 1;
	time->year = tm.year + 1900;
	return ret;
}

static int rtc_write(const char *func, unsigned long cmd, const SUTime *time)
{
	struct rtc_time tm = { 0 };

	if (!time)
		return -1;

	tm.sec = time->sec;
	tm.min = time->min;
	tm.hour = time->hour;
	tm.mday = time->mday;
	tm.mon = time->mon - 1;
	tm.year = time->year - 1900;
	return rtc_call(func, "RTC_ALM_READ", cmd, &tm);
}

SU_API int SU_Base_GetTime(SUTime *time)
{
	return rtc_read(__func__, RTC_RD_TIME, time);
}

SU_API int SU_Base_SetTime(SUTime *time)
{
	return rtc_write(__func__, RTC_SET_TIME, time);
}

SU_API int SU_Base_SetAlarm(SUTime *time)
{
	return rtc_write(__func__, RTC_ALM_SET, time);
}

SU_API int SU_Base_GetAlarm(SUTime *time)
{
	return rtc_read(__func__, RTC_ALM_READ, time) < 0 ? -1 : 0;
}

/* Is the alarm later than now? */
static int time_compare(void)
{
	SUTime now, alarm;

	if (SU_Base_GetTime(&now) < 0 || SU_Base_GetAlarm(&alarm) < 0) {
		err("SU_Base_GetTime() error\n");
		return 0;
	}

	if (alarm.year != now.year)
		return alarm.year > now.year;
	if (alarm.mon != now.mon)
		return alarm.mon > now.mon;
	if (alarm.mday != now.mday)
		return alarm.mday > now.mday;
	if (alarm.hour != now.hour)
		return alarm.hour > now.hour;
	if (alarm.min != now.min)
		return alarm.min > now.min;
	return alarm.sec > now.sec;
}

SU_API int SU_Base_EnableAlarm(void)
{
	if (!time_compare()) {
		err("Alarm Time Invalid ,forbid to enable alram\n");
		return -1;
	}
	return rtc_call(__func__, "RTC_AIE_ON", RTC_AIE_ON, NULL);
}

SU_API int SU_Base_DisableAlarm(void)
{
	return rtc_call(__func__, "RTC_AIE_OFF", RTC_AIE_OFF, NULL);
}

/* A timeout and an error of select() are only logged. */
SU_API int SU_Base_PollingAlarm(uint32_t timeoutMsec)
{
	struct timeval tv = {
		.tv_sec = timeoutMsec / 1000,
		.tv_usec = timeoutMsec % 1000 * 1000,
	};
	fd_set set;
	int fd;
	int n;

	fd = rtc_open(__func__, O_RDONLY);
	if (fd < 0)
		return -1;

	/* The original writes behind the set. */
	if (fd >= FD_SETSIZE) {
		close(fd);
		return -1;
	}

	FD_ZERO(&set);
	FD_SET(fd, &set);
	n = select(fd + 1, &set, NULL, NULL, &tv);
	if (n < 0)
		err("select error: %s\n", strerror(errno));
	else if (!n)
		err("select timeout: %s\n", strerror(errno));

	close(fd);
	return 0;
}

#ifdef SOC_T41
/* A value for a register of the RTC block, whose driver passes it on. */
struct rtc_reg_write {
	unsigned int unused;
	unsigned int offset;
	unsigned int value;
};

#define RTC_WRITE_REG	_IOW('R', 0x09, int)
#define RTC_WKUP_REG	0x2c
#define RTC_WKUP_KEY	0xd2ad2d28
#define RTC_WKUP_ALARM	0xd2ad2d29

SU_API int SU_Base_SetWkupMode(SUWkup mode)
{
	struct rtc_reg_write reg = { .offset = RTC_WKUP_REG };
	int ret = -1;
	int fd;

	fd = rtc_open(__func__, O_RDWR);
	if (fd < 0)
		return -1;

	if (mode == WKUP_KEY || mode == WKUP_ALARM) {
		reg.value = mode == WKUP_KEY ? RTC_WKUP_KEY : RTC_WKUP_ALARM;
		if (ioctl(fd, RTC_WRITE_REG, &reg) < 0)
			err("IOCTL RTC_ALM_READ fail \n");
		else
			ret = 0;
	}

	/* The original leaves it open for an unknown mode. */
	close(fd);
	return ret;
}
#endif

SU_API int SU_Base_SUTime2Raw(SUTime *suTime, uint32_t *rawTime)
{
	unsigned int year, mon, days;

	if (!suTime) {
		err("*suTime is invalid\n");
		return -1;
	}
	if (!rawTime) {
		err("*rawTime is invalid\n");
		return -1;
	}

	/* March is month 1, so that the leap day ends the year. */
	year = suTime->year;
	mon = suTime->mon - 2;
	if (suTime->mon <= 2) {
		mon += 12;
		year--;
	}

	days = year * 365 + year / 4 - year / 100 + year / 400 +
	       367 * mon / 12 + suTime->mday;
	days -= 719499;		/* the same sum for 1970-01-00 */

	*rawTime = ((days * 24 + suTime->hour) * 60 + suTime->min) * 60 +
		   suTime->sec;
	return 0;
}

static int is_leap_year(unsigned int year)
{
	return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

/* Leap days before the first of January of year. */
static unsigned int leap_days(unsigned int year)
{
	year--;
	return year / 4 - year / 100 + year / 400;
}

SU_API int SU_Base_Raw2SUTime(uint32_t *rawTime, SUTime *suTime)
{
	static const unsigned char month_days[12] = {
		31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
	};
	unsigned int year, mon, secs;
	int days;

	if (!suTime) {
		err("*suTime is invalid\n");
		return -1;
	}
	if (!rawTime) {
		err("*rawTime is invalid\n");
		return -1;
	}

	days = *rawTime / 86400;
	secs = *rawTime % 86400;

	year = 1970 + days / 365;
	days -= (year - 1970) * 365 + leap_days(year) - leap_days(1970);
	if (days < 0) {
		year--;
		days += 365 + is_leap_year(year);
	}

	for (mon = 0; mon < 11; mon++) {
		int n = month_days[mon] + (mon == 1 && is_leap_year(year));

		if (days < n)
			break;
		days -= n;
	}

	suTime->year = year - 1900;	/* sic, see su_base.h */
	suTime->mon = mon;
	suTime->mday = days + 1;
	suTime->hour = secs / 3600;
	suTime->min = secs % 3600 / 60;
	suTime->sec = secs % 60;
	return 0;
}
