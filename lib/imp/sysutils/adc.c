/* SPDX-License-Identifier: MIT */
/*
 * Auxiliary ADC channels: one device file per channel.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <sysutils/su_adc.h>
#include "sysutils.h"

#define TAG		"ADC"

#if defined(SOC_T40) || defined(SOC_T41)
#define ADC_DEVICE	"/dev/ingenic_adc_aux_"
#define ADC_ENABLE	1	/* the messages still say 0 and 1 */
#define ADC_DISABLE	2
#else
#define ADC_DEVICE	"/dev/jz_adc_aux_"
#define ADC_ENABLE	0
#define ADC_DISABLE	1
#define ADC_SET_VREF	2	/* T23 only */
#endif

#define ADC_VREF_MV	1800

#define err(...)	su_log(TAG, IMP_LOG_LEVEL_ERROR, __VA_ARGS__)

static int adc_fd[ADC_CHANNELS];
static int adc_ready;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void close_channels(int count)
{
	int i;

	for (i = 0; i < count; i++)
		close(adc_fd[i]);
}

SU_API int SU_ADC_Init(void)
{
	char path[32];
	int ret = -1;
	int i;

	pthread_mutex_lock(&lock);
	if (adc_ready) {	/* the original opens all once more */
		pthread_mutex_unlock(&lock);
		return 0;
	}

	for (i = 0; i < ADC_CHANNELS; i++) {
		sprintf(path, "%s%d", ADC_DEVICE, i);
		adc_fd[i] = open(path, O_RDONLY);
		if (adc_fd[i] < 0)
			break;
	}

	if (i == ADC_CHANNELS) {
		adc_ready = 1;
		ret = 0;
	} else {
#if defined(SOC_T40) || defined(SOC_T41)
		err("open path %s error !\n", path);
#else
		err("open error !\n");
#endif
		/*
		 * Up to T31 the original closes the first channel for ever
		 * here. On T40 and T41 it leaves the channels open.
		 */
		close_channels(i);
	}
	pthread_mutex_unlock(&lock);

	return ret;
}

SU_API int SU_ADC_Exit(void)
{
	pthread_mutex_lock(&lock);
	if (adc_ready) {
		/* Not so in the original: it goes on with the closed files. */
		adc_ready = 0;
		close_channels(ADC_CHANNELS);
	}
	pthread_mutex_unlock(&lock);

	return 0;
}

/* Returns the file of a channel, or -1. func is the caller, for the log. */
static int channel_fd(const char *func, uint32_t chn_num)
{
	int fd = -1;

	pthread_mutex_lock(&lock);
	if (!adc_ready)
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR, "adc is NULL !\n");
	else if (chn_num >= ADC_CHANNELS)
		su_log_as(func, TAG, IMP_LOG_LEVEL_ERROR, "chn_num error !\n");
	else
		fd = adc_fd[chn_num];
	pthread_mutex_unlock(&lock);

	return fd;
}

SU_API int SU_ADC_EnableChn(uint32_t chn_num)
{
	int fd = channel_fd(__func__, chn_num);

	if (fd < 0)
		return -1;

#ifdef HAVE_ADC_VREF
	{
		int vref = ADC_VREF_MV;

		if (ioctl(fd, ADC_SET_VREF, &vref) < 0) {
			err("Failed to set reference voltage!\n");
			return -1;
		}
	}
#endif
	if (ioctl(fd, ADC_ENABLE) < 0) {
		err("%s(%d):chn_num=%d, ioctl(%d, 0):%s!\n",
		    __func__, __LINE__, chn_num, fd, strerror(errno));
		return -1;
	}
	return 0;
}

SU_API int SU_ADC_DisableChn(uint32_t chn_num)
{
	int fd = channel_fd(__func__, chn_num);

	if (fd < 0)
		return -1;

	if (ioctl(fd, ADC_DISABLE) < 0) {
		err("%s(%d):chn_num=%d, ioctl(%d, 1):%s!\n",
		    __func__, __LINE__, chn_num, fd, strerror(errno));
		return -1;
	}
	return 0;
}

SU_API int SU_ADC_GetChnValue(uint32_t chn_num, int *value)
{
	int fd = channel_fd(__func__, chn_num);

	if (fd < 0)
		return -1;
	if (!value) {
		err("value error !\n");
		return -1;
	}

	if (read(fd, value, sizeof(*value)) < 0) {
		err("%s(%d):chn_num=%d, read(%d) failed:%s!\n",
		    __func__, __LINE__, chn_num, fd, strerror(errno));
		return -1;
	}
	return 0;
}
