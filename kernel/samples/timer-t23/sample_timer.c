/*
 * User program for the timer driver, not built with the modules:
 * <cross compiler>gcc -o sample_timer sample_timer.c
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define TIMER_STOP 0x1
#define TIMER_START 0x2
#define TIMER_SET_TIME 0x3

int main(int argc, const char *argv[])
{
	const char *path = "/dev/timer";
	unsigned int time;
	char ch;
	int fd, ret;

	fd = open(path, O_RDWR);
	if (fd < 0) {
		printf("open %s failed:%s\n", path, strerror(errno));
		return -1;
	}
	while (1) {
		printf("\nSTOP:1  START:2  SET_TIME:3  Exit:q\n");
		printf("choose:");
		fflush(stdout);
		if (scanf(" %c", &ch) != 1)
			break;
		ret = 0;
		if (ch == '1') {
			ret = ioctl(fd, TIMER_STOP, 0);
		} else if (ch == '2') {
			ret = ioctl(fd, TIMER_START, 0);
		} else if (ch == '3') {
			printf("time:");
			fflush(stdout);
			if (scanf("%u", &time) != 1)
				break;
			ret = ioctl(fd, TIMER_SET_TIME, &time);
		} else if (ch == 'q') {
			printf("Exit\n");
			break;
		}
		if (ret < 0)
			printf("ioctl failed:%s\n", strerror(errno));
	}
	close(fd);
	return 0;
}
