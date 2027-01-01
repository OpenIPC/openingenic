/* SPDX-License-Identifier: MIT */
/*
 * GPIO keys: events come from the input device, single keys are turned on
 * and off through the sysfs files of the gpio-keys driver.
 */
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <sysutils/su_misc.h>
#include "sysutils.h"

#define TAG		"SU_Key"
#define INPUT_DIR	"/dev/input"
#define KEYS_NAME	"gpio-keys"
#define KEYS_FILE	"/sys/devices/platform/gpio-keys/keys"
#define DISABLED_FILE	"/sys/devices/platform/gpio-keys/disabled_keys"

#define MAX_KEYS	31
#define FILE_SIZE	128			/* read at once */
#define LIST_SIZE	(MAX_KEYS * 6 + 1)	/* "65535," each */
#define NAME_SIZE	79

#define EV_KEY		1
#define EVIOCGNAME(len)	_IOC(_IOC_READ, 'E', 0x06, len)

#define err(...)	su_log(TAG, IMP_LOG_LEVEL_ERROR, __VA_ARGS__)
#define dbg(...)	su_log(TAG, IMP_LOG_LEVEL_DEBUG, __VA_ARGS__)

/* What the kernel returns, whatever the time_t of the C library is. */
struct key_event {
	int sec;
	int usec;
	unsigned short type;
	unsigned short code;
	int value;
};

static struct {
	unsigned short code;
	unsigned short disabled;
} keys[MAX_KEYS];
static int key_count = -1;	/* not loaded yet */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* buf has one byte more than FILE_SIZE; the original has not. */
static int read_line(int fd, char *buf)
{
	ssize_t n = read(fd, buf, FILE_SIZE);
	char *p;

	if (n < 0)
		return -1;
	buf[n] = '\0';

	p = strrchr(buf, '\n');
	if (p)
		*p = '\0';
	p = strrchr(buf, '\r');
	if (p)
		*p = '\0';
	return 0;
}

/* The name is as in the log of the original. */
static int load_globle_keys(void)
{
	unsigned short codes[MAX_KEYS];
	char buf[FILE_SIZE + 1];
	char *save = NULL;
	char *p;
	int count = 0;
	int fd;
	int i;

	fd = open(KEYS_FILE, O_RDONLY);
	if (fd < 0) {
		err("open keys error:%s\n", strerror(errno));
		return -1;
	}
	if (read_line(fd, buf)) {
		err("read keys error:%s\n", strerror(errno));
		close(fd);	/* the original leaves it open */
		return -1;
	}
	close(fd);

	for (p = strtok_r(buf, ",", &save); p; p = strtok_r(NULL, ",", &save)) {
		if (count == MAX_KEYS) {
			err("Too many keys\n");
			return -1;
		}
		codes[count++] = atoi(p);
	}

	dbg("keys:");
	for (i = 0; i < count; i++) {
		keys[i].code = codes[i];
		keys[i].disabled = 0;
		dbg(" (%d, %d)", keys[i].code, keys[i].disabled);
	}
	dbg("Total %d keys\n", count);
	key_count = count;

	return 0;
}

/* Cut the item that p is at out of its list, with the comma behind it. */
static void cut_item(char *p)
{
	char *next = strchr(p, ',');

	if (next)
		memmove(p, next + 1, strlen(next + 1) + 1);
	else
		*p = '\0';
}

/*
 * Change the list of disabled keys as read from the driver: add all items of
 * list to it, or take them out. Returns the number of changes. Every comma
 * in list up to the last item looked at becomes a NUL.
 *
 * Careful, as in the original: "1" is also found in "116".
 */
static int edit_list(char *disabled, char *list, int add)
{
	int changes = 0;
	char *item, *comma, *hit;

	for (item = list; item; item = comma ? comma + 1 : NULL) {
		comma = strchr(item, ',');
		if (comma)
			*comma = '\0';

		hit = strstr(disabled, item);
		if (add && !hit) {
			strcat(disabled, ",");
			strcat(disabled, item);
			changes++;
		} else if (!add && hit) {
			cut_item(hit);
			changes++;
		}
	}

	return changes;
}

/*
 * Bring the driver in line with keys[]: tell it either all disabled keys, or
 * all that are not. func is the name of the function in the original's log.
 */
static int update_keys(const char *func, int disable)
{
	/* The list of the driver, and room to add every key to it. */
	char disabled[FILE_SIZE + 1 + LIST_SIZE] = "";
	char list[LIST_SIZE] = "";
	const char *what;
	int changes = 1;
	int len = 0;
	int fd;
	int i;

	for (i = 0; i < key_count; i++)
		if (keys[i].disabled == disable)
			len += sprintf(list + len, "%d,", keys[i].code);
	if (!len)
		return 0;
	list[len - 1] = '\0';
	su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG, "%s key buf:%s\n",
		  disable ? "disabled" : "enabled", list);

	fd = open(DISABLED_FILE, O_RDWR);
	if (fd < 0) {
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR, "open %s error:%s\n",
			  DISABLED_FILE, strerror(errno));
		return -1;
	}

	what = "read";
	if (read_line(fd, disabled))
		goto fail;

	if (disabled[0]) {
		changes = edit_list(disabled, list, disable);
	} else if (disable) {
		strcpy(disabled, list);
	} else {
		close(fd);
		return 0;
	}

	if (changes) {
		/*
		 * This length is wrong, but it is what the original writes:
		 * edit_list() left only the first item in list.
		 */
		what = "write";
		if (write(fd, disabled, strlen(list) + 1) < 0)
			goto fail;
		what = "read back";
		if (read_line(fd, disabled))
			goto fail;
	}

	if (!disable)
		su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG,
			  "%s(%d):disabled keys = %s, needenablecnt = %d\n",
			  func, __LINE__, disabled, changes);
	else if (!changes)
		su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG,
			  "%s(%d):disabled keys = %s, needdisablecnt = %d\n",
			  func, __LINE__, disabled, changes);
	else
		su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG,
			  "%s(%d):disabled keys = %s\n",
			  func, __LINE__, disabled);
	close(fd);
	return 0;

fail:
	su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR, "%s disabled_keys error: %s\n",
		  what, strerror(errno));
	close(fd);
	return -1;
}

/* A key that the driver does not have changes nothing, but is no error. */
static int set_key(const char *func, int code, int disable)
{
	int ret = 0;
	int i;

	pthread_mutex_lock(&lock);
	if (key_count < 0)
		ret = load_globle_keys();
	if (!ret) {
		for (i = 0; i < key_count; i++) {
			if (keys[i].code == code) {
				keys[i].disabled = disable;
				break;
			}
		}
		ret = update_keys(disable ? "update_disabled_keys" :
					    "update_enabled_keys", disable);
	}
	pthread_mutex_unlock(&lock);

	if (ret)
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR, "%s error\n", func);
	return ret;
}

SU_API int SU_Key_EnableEvent(int keyCode)
{
	return set_key(__func__, keyCode, 0);
}

SU_API int SU_Key_DisableEvent(int keyCode)
{
	return set_key(__func__, keyCode, 1);
}

SU_API int SU_Key_OpenEvent(void)
{
	/* Stays empty, not random, when no device has the right name. */
	char path[sizeof(INPUT_DIR) + 1 + 256] = "";
	char name[NAME_SIZE + 1];
	struct dirent *ent;
	DIR *dir;
	int ret;
	int fd;

	dir = opendir(INPUT_DIR);
	if (!dir) {
		err("open input dir error\n");
		return -1;
	}

	while ((ent = readdir(dir))) {
		fd = openat(dirfd(dir), ent->d_name, O_RDONLY);
		if (fd < 0) {
			err("openat error\n");
			continue;
		}

		memset(name, 0, sizeof(name));
		ret = ioctl(fd, EVIOCGNAME(NAME_SIZE), name);
		close(fd);
		if (ret < 1) {
			su_log(TAG, IMP_LOG_LEVEL_VERBOSE,
			       "could not get device name for %s/%s: %s\n",
			       INPUT_DIR, ent->d_name, strerror(errno));
			continue;
		}

		if (!strcmp(name, KEYS_NAME)) {
			snprintf(path, sizeof(path), "%s/%s",
				 INPUT_DIR, ent->d_name);
			dbg("GPIO key device : %s", path);
			break;
		}
	}
	closedir(dir);

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		err("open %s error: %s\n", path, strerror(errno));
		return -1;
	}
	return fd;
}

SU_API int SU_Key_CloseEvent(int evfd)
{
	return close(evfd);
}

SU_API int SU_Key_ReadEvent(int evfd, int *keyCode, SUKeyEvent *event)
{
	struct key_event ev;

	do {
		memset(&ev, 0, sizeof(ev));
		if (read(evfd, &ev, sizeof(ev)) < 1) {
			err("read key event error: %s\n", strerror(errno));
			return -1;
		}
	} while (ev.type != EV_KEY);

	/* The original keeps 8 bits of the code. */
	*keyCode = ev.code & 0xff;
	dbg("Key:%d type:%d ", *keyCode, ev.type);
	if (ev.value) {
		dbg("KEY_PRESSED\n");
		*event = KEY_PRESSED;
	} else {
		dbg("KEY_RELEASED\n");
		*event = KEY_RELEASED;
	}
	return 0;
}
