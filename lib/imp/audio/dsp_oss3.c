/* SPDX-License-Identifier: MIT */
/* The second /dev/dsp interface (T23, T40, T41), numbers from the driver's audio_dsp.h. */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "deps.h"
#include "dsp.h"

#if OSS3

#define DEV "/dev/dsp"

struct param { unsigned rate; uint16_t format, channel; };
struct volume { unsigned channel, gain[VOLUME_SIDES]; };
struct ao_stream { void *data; unsigned size; };
struct ai_stream {
	void *data;
	unsigned size;
	void *aec;
	unsigned aec_size;
#if GEN3
	/* the kernel's struct timeval: 32 bits each, whatever libc has */
	int32_t *time;
#endif
};

#define DMIC_SET_VOLUME		_IOR('P', 87, int)
#define AO_SET_GAIN		_IOR('P', 88, struct volume)
#define AO_SET_DGAIN		_IOR('P', 89, struct volume)
#define AI_SET_GAIN		_IOR('P', 90, struct volume)
#define AI_SET_DGAIN		_IOR('P', 91, struct volume)
#define AI_DISABLE_AEC		_IOR('P', 92, int)
#define AI_ENABLE_AEC		_IOR('P', 93, int)
#define AO_ENABLE_STREAM	_IOR('P', 94, int)
#define AO_DISABLE_STREAM	_IOR('P', 95, int)
#define AI_ENABLE_STREAM	_IOR('P', 96, int)
#define AI_DISABLE_STREAM	_IOR('P', 97, int)
#define AI_GET_STREAM		_IOR('P', 98, struct ai_stream)
#define AO_SET_STREAM		_IOR('P', 99, struct ao_stream)
#define AO_CLEAR_STREAM		_IOR('P', 100, int)
#define AO_FLUSH_STREAM		_IOR('P', 101, int)
#define DMIC_DISABLE_AEC	_IOR('P', 103, int)
#define DMIC_ENABLE_AEC		_IOR('P', 104, int)
#define DMIC_GET_STREAM		_IOR('P', 105, struct ai_stream)
#define DMIC_ENABLE_STREAM	_IOR('P', 106, int)
#define AO_SET_PARAM		_IOR('P', 111, struct param)
#define AI_SET_PARAM		_IOR('P', 113, struct param)
#define DMIC_SET_PARAM		_IOR('P', 115, struct param)

static int close_failed(struct dsp *d)
{
	int e = errno;

	/* fix: the descriptor stayed open after a failed start */
	close(d->fd);
	d->fd = -1;
	errno = e;
	return -1;
}

static int set_volume(struct dsp *d, unsigned req, int gain)
{
	struct volume v = { .channel = d->channels };
	int i;

	for (i = 0; i < VOLUME_SIDES; i++) v.gain[i] = gain;
	return ioctl(d->fd, req, &v);
}

static int get_stream(struct dsp *d, unsigned req, void *buf, void *ref, int len, int64_t *ts)
{
	struct ai_stream s = { buf, len, ref, ref ? len / d->channels : 0 };
#if GEN3
	int32_t t[2] = { 0 };

	s.time = t;
#endif
	if (ioctl(d->fd, req, &s)) return -1;
#if GEN3
	*ts = t[0] * 1000000LL + t[1];
#endif
	return s.size;
}

#define TAG "ai"

int dsp_ai_open(struct dsp *d, IMPAudioIOAttr *attr)
{
	struct param p = { attr->samplerate, 16, attr->chnCnt };

	d->channels = attr->chnCnt;
	d->fd = open(DEV, O_RDONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("Open ai dev %s error %s\n", DEV, strerror(errno));
		return -1;
	}
	if (ioctl(d->fd, AI_SET_PARAM, &p))
		ERR("ai Device AMIC_AI_SET_PARAM error.\n");
	else if (ioctl(d->fd, AI_ENABLE_STREAM, 1))
		ERR("ai dev AMIC_AI_ENABLE_STREAM error %s\n", strerror(errno));
	else
		return 0;
	return close_failed(d);
}

int dsp_ai_close(struct dsp *d)
{
	if (d->fd <= 0) return 0;
	if (ioctl(d->fd, AI_DISABLE_STREAM, 1)) {
		ERR("ai dev AMIC_AI_DISABLE_STREAM error %s\n", strerror(errno));
		return close_failed(d);
	}
	close(d->fd);
	d->fd = -1;
	return 0;
}

int dsp_ai_set_gain(struct dsp *d, int gain)
{
	if (!set_volume(d, AI_SET_GAIN, gain)) return 0;
	ERR("ai err: set ai front gain %s\n", strerror(errno));
	return -1;
}

#if HAVE_DGAIN
int dsp_ai_set_dgain(struct dsp *d, int gain)
{
	if (!set_volume(d, AI_SET_DGAIN, gain)) return 0;
	ERR("ai err: set ai front gain %s\n", strerror(errno));
	return -1;
}
#endif

int dsp_ai_enable_aec(struct dsp *d, int *offset)
{
	int r;

	*offset = 0;
	r = ioctl(d->fd, AI_ENABLE_AEC, offset);
	if (r) ERR("ai err: AMIC_AI_ENABLE_AEC %s\n", strerror(errno));
	return r;
}

int dsp_ai_disable_aec(struct dsp *d)
{
	int on = 0;
	int r = ioctl(d->fd, AI_DISABLE_AEC, &on);

	if (r) ERR("ai err: AMIC_AI_DISABLE_AI %s\n", strerror(errno));
	return r;
}

int dsp_ai_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts)
{
	int r = get_stream(d, AI_GET_STREAM, buf, ref, len, ts);

	if (r < 0) ERR("ai AMIC_AI_GET_STREAM error %s\n", strerror(errno));
	return r;
}

#undef TAG
#define TAG "ao"

int dsp_ao_open(struct dsp *d, IMPAudioIOAttr *attr)
{
	struct param p = { attr->samplerate, 16, attr->soundmode };

	d->channels = 1;
	d->fd = open(DEV, O_WRONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("open %s error\n", DEV);
		return -1;
	}
	if (ioctl(d->fd, AO_SET_PARAM, &p))
		ERR("Ao Device AMIC_AO_SET_PARAM error.\n");
	else if (ioctl(d->fd, AO_ENABLE_STREAM, 1))
		ERR("Ao Device set AMIC_AO_ENABLE_STREAM error.\n");
	else
		return 0;
	return close_failed(d);
}

int dsp_ao_close(struct dsp *d)
{
	if (ioctl(d->fd, AO_DISABLE_STREAM, 1))
		ERR("Ao Device set AMIC_AO_DISABLE_STREAM error.\n");
	if (d->fd > 0) close(d->fd);
	d->fd = -1;
	return 0;
}

int dsp_ao_set_gain(struct dsp *d, int gain)
{
	int r = set_volume(d, AO_SET_GAIN, gain);

	if (r) printf("err: %s\n", strerror(errno));
	return r;
}

int dsp_ao_write(struct dsp *d, void *buf, int len)
{
	struct ao_stream s = { buf, len };

	if (ioctl(d->fd, AO_SET_STREAM, &s)) printf("err: %s\n", strerror(errno));
	return s.size;
}

int dsp_ao_clear(struct dsp *d)
{
	if (!ioctl(d->fd, AO_CLEAR_STREAM, 0)) return 0;
	ERR("Ao Device set SNDCTL_EXT_FLUSH_STREAM error.\n");
	printf("err: %s\n", strerror(errno));
	return -1;
}

int dsp_ao_sync(struct dsp *d)
{
	if (!ioctl(d->fd, AO_FLUSH_STREAM, 0)) return 0;
	ERR("Ao Device set AMIC_AO_FLUSH_STREAM error.\n");
	printf("err: %s\n", strerror(errno));
	return -1;
}

#if HAVE_DGAIN
int dsp_ao_set_dgain(struct dsp *d, int gain)
{
	int r = set_volume(d, AO_SET_DGAIN, gain);

	if (r) printf("err: %s\n", strerror(errno));
	return r;
}
#endif

#if HAVE_DMIC
#undef TAG
#define TAG "dmic"

/* fix: with dmic_enable=0, the default, the driver sets up nothing for the array, and the kernel crashes in the first ioctl for it */
static int switched_off(void)
{
	char c;
	int fd = open("/sys/module/audio/parameters/dmic_enable", O_RDONLY | O_CLOEXEC), n;

	if (fd < 0) return 0;
	n = read(fd, &c, 1);
	close(fd);
	return n == 1 && c == '0';
}

int dsp_dmic_open(struct dsp *d, IMPDmicAttr *attr)
{
	struct param p = { attr->samplerate, attr->bitwidth, attr->chnCnt };

	if (switched_off()) {
		ERR("the audio driver was loaded with dmic_enable=0\n");
		return -1;
	}
	d->channels = attr->chnCnt;
	d->fd = open(DEV, O_RDONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("Open dev %s error %s\n", DEV, strerror(errno));
		return -1;
	}
	if (ioctl(d->fd, DMIC_SET_PARAM, &p))
		ERR("ai  DMIC_AI_SET_PARAM error.\n");
	else if (ioctl(d->fd, DMIC_ENABLE_STREAM, 1))
		ERR("ai dev DMIC_AI_ENABLE_STREAM error %s\n", strerror(errno));
	else
		return 0;
	return close_failed(d);
}

/* The stream of the array is never switched off, only closed. */
int dsp_dmic_close(struct dsp *d)
{
	if (d->fd > 0) close(d->fd);
	d->fd = -1;
	return 0;
}

int dsp_dmic_set_gain(struct dsp *d, int gain)
{
	return ioctl(d->fd, DMIC_SET_VOLUME, &gain);
}

int dsp_dmic_enable_aec(struct dsp *d, int *offset)
{
	int r;

	*offset = 0;
	r = ioctl(d->fd, DMIC_ENABLE_AEC, offset);
	if (r) ERR("error:(%s,%d), DMIC_ENABLE_AEC failed.\n", "_dmic_dev_enable_aec", __LINE__);
	INFO("Sample offset between DMIC and AEC is %d.\n", *offset);
	return r;
}

int dsp_dmic_disable_aec(struct dsp *d)
{
	int on = 0;
	int r = ioctl(d->fd, DMIC_DISABLE_AEC, &on);

	if (r) ERR("error:(%s,%d), DMIC_DISABLE_AEC failed.\n", "_dmic_dev_disable_aec", __LINE__);
	return r;
}

int dsp_dmic_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts)
{
	int r = get_stream(d, DMIC_GET_STREAM, buf, ref, len, ts);

	if (r < 0) ERR("dmic DMIC_GET_AI_STREAM error,%s\n", strerror(errno));
	return r;
}
#endif

#endif
