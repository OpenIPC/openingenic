/* SPDX-License-Identifier: MIT */
/*
 * LEDs that the board file defines as regulators.
 */
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include <sysutils/su_misc.h>
#include "sysutils.h"

/* The messages go to standard output, not to the log, and have no newline. */
SU_API int SU_LED_Command(int ledNum, SULedCmd cmd)
{
	char path[64];
	int ret = 0;
	int fd;

	sprintf(path, "/proc/board/power/led%d", ledNum);
	fd = open(path, O_WRONLY);
	if (fd < 0) {
		printf("open %s error: %s", path, strerror(errno));
		return -1;
	}

	if (write(fd, cmd == LED_OFF ? "0" : "1", 1) != 1) {
		printf("write %s error: %s", path, strerror(errno));
		ret = -1;
	}

	close(fd);	/* the original forgets this after an error */
	return ret;
}
