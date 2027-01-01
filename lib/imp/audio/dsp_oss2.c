/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "deps.h"
#include "dsp.h"

#if !OSS3

#define DEV "/dev/dsp"

struct ao_stream { void *data; unsigned size; };
struct ai_stream { void *data, *aec; unsigned size; };

/* sys/soundcard.h names, sizes as on MIPS */
#define SNDCTL_DSP_SPEED	_IOWR('P', 2, int)
#define SNDCTL_DSP_SETFMT	_IOWR('P', 5, int)
#define SNDCTL_DSP_CHANNELS	_IOWR('P', 6, int)

#define EXT_SET_REPLAY_VOLUME	_IOR('P', 90, int)
#define EXT_SET_RECORD_VOLUME	_IOR('P', 91, int)
#define EXT_DISABLE_AEC		_IOR('P', 100, int)
#define EXT_ENABLE_AEC		_IOR('P', 101, int)
#define EXT_ENABLE_STREAM	_IOR('P', 102, int)
#define EXT_DISABLE_STREAM	_IOR('P', 103, int)
#define EXT_GET_AI_STREAM	_IOR('P', 104, struct ai_stream)
#define EXT_SET_AO_STREAM	_IOR('P', 105, struct ao_stream)
#define EXT_FLUSH_STREAM	_IOR('P', 106, int)
#define EXT_SYNC_STREAM		_IOR('P', 107, int)

static int close_failed(struct dsp *d)
{
	int e = errno;

	/* fix: the descriptor stayed open after a failed start */
	close(d->fd);
	d->fd = -1;
	errno = e;
	return -1;
}

#define TAG "ai"

int dsp_ai_open(struct dsp *d, IMPAudioIOAttr *attr)
{
	int channels = 1, bits = 16;

	d->channels = 1;
	d->fd = open(DEV, O_RDONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("open ai dev %s error %s\n", DEV, strerror(errno));
		return -1;
	}
	if (ioctl(d->fd, SNDCTL_DSP_SPEED, &attr->samplerate))
		ERR("ioctl mic set samplerate %d error %s\n", attr->samplerate, strerror(errno));
	else if (ioctl(d->fd, SNDCTL_DSP_CHANNELS, &channels))
		ERR("ai dev SNDCTL_DSP_CHANNELS error %s\n", strerror(errno));
	else if (ioctl(d->fd, SNDCTL_DSP_SETFMT, &bits))
		ERR("ai dev SNDCTL_DSP_SETFMT error %s\n", strerror(errno));
	else if (ioctl(d->fd, EXT_ENABLE_STREAM, 1))
		ERR("ai dev SNDCTL_EXT_ENABLE_STREAM error %s\n", strerror(errno));
	else
		return 0;
	return close_failed(d);
}

int dsp_ai_close(struct dsp *d)
{
	if (d->fd > 0) close(d->fd);
	d->fd = -1;
	return 0;
}

int dsp_ai_set_gain(struct dsp *d, int gain)
{
	int r = ioctl(d->fd, EXT_SET_RECORD_VOLUME, &gain);

	if (r) ERR("err: set ai gain %s\n", strerror(errno));
	return r;
}

int dsp_ai_enable_aec(struct dsp *d, int *offset)
{
	int on = 1;
	int r = ioctl(d->fd, EXT_ENABLE_AEC, &on);

	if (r) ERR("err: SNDCTL_EXT_ENABLE_AEC %s\n", strerror(errno));
	return r;
}

int dsp_ai_disable_aec(struct dsp *d)
{
	int on = 0;
	int r = ioctl(d->fd, EXT_DISABLE_AEC, &on);

	if (r) ERR("err: SNDCTL_EXT_DISABLE_AEC %s\n", strerror(errno));
	return r;
}

int dsp_ai_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts)
{
	struct ai_stream s = { buf, ref, len };

	if (ioctl(d->fd, EXT_GET_AI_STREAM, &s)) {
		ERR("ai SNDCTL_EXT_GET_AI_STREAM error %s\n", strerror(errno));
		return -1;
	}
	return s.size;
}

#undef TAG
#define TAG "ao"

int dsp_ao_open(struct dsp *d, IMPAudioIOAttr *attr)
{
	int rate = attr->samplerate, bits = 16;

	d->channels = 1;
	d->fd = open(DEV, O_WRONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("open %s error\n", DEV);
		return -1;
	}
	if (rate && ioctl(d->fd, SNDCTL_DSP_SPEED, &rate)) {
		ERR("ao set play samplerate error!!\n");
		return close_failed(d);
	}
	if (ioctl(d->fd, SNDCTL_DSP_CHANNELS, &attr->soundmode))
		ERR("Ao Device set channel count error.\n");
	if (ioctl(d->fd, SNDCTL_DSP_SETFMT, &bits))
		ERR("Ao Device set SNDCTL_DSP_SETFMT error.\n");
	else if (ioctl(d->fd, EXT_ENABLE_STREAM, 1))
		ERR("Ao Device set SNDCTL_EXT_ENABLE_STREAM error.\n");
	else
		return 0;
	return close_failed(d);
}

int dsp_ao_close(struct dsp *d)
{
	if (ioctl(d->fd, EXT_DISABLE_STREAM, 1))
		ERR("Ao Device set SNDCTL_EXT_DISABLE_STREAM error.\n");
	if (d->fd > 0) close(d->fd);
	d->fd = -1;
	return 0;
}

int dsp_ao_set_gain(struct dsp *d, int gain)
{
	int r = ioctl(d->fd, EXT_SET_REPLAY_VOLUME, &gain);

	if (r) printf("err: %s\n", strerror(errno));
	return r;
}

int dsp_ao_write(struct dsp *d, void *buf, int len)
{
	struct ao_stream s = { buf, len };

	if (ioctl(d->fd, EXT_SET_AO_STREAM, &s)) printf("err: %s\n", strerror(errno));
	return s.size;
}

int dsp_ao_clear(struct dsp *d)
{
	if (!ioctl(d->fd, EXT_FLUSH_STREAM, 0)) return 0;
	ERR("Ao Device set SNDCTL_EXT_FLUSH_STREAM error.\n");
	printf("err: %s\n", strerror(errno));
	return -1;
}

int dsp_ao_sync(struct dsp *d)
{
	if (!ioctl(d->fd, EXT_SYNC_STREAM, 0)) return 0;
	ERR("Ao Device set SNDCTL_EXT_SYNC_STREAM error.\n");
	printf("err: %s\n", strerror(errno));
	return -1;
}

#if HAVE_DMIC
#undef TAG
#define TAG "dmic"

/* The driver of the array has some numbers of its own. */
#define DMIC_SET_GAIN		0x200
#define DMIC_GET_AI_STREAM	0x300
#ifdef CHIP_T30
#define DMIC_ENABLE_STREAM	_IOR('P', 102, int)
#else
#define DMIC_ENABLE_STREAM	_IOR('P', 112, int)
#endif

int dsp_dmic_open(struct dsp *d, IMPDmicAttr *attr)
{
	int channels = MAX_DMIC == 1 ? 1 : attr->chnCnt, bits = attr->bitwidth;

	d->channels = channels;
	d->fd = open(DEV, O_RDONLY | O_CLOEXEC);
	if (d->fd < 0) {
		ERR("open dev %s error %s\n", DEV, strerror(errno));
		return -1;
	}
	if (ioctl(d->fd, SNDCTL_DSP_SPEED, &attr->samplerate))
		ERR("ioctl mic set samplerate %d error %s\n", attr->samplerate, strerror(errno));
	else if (ioctl(d->fd, SNDCTL_DSP_CHANNELS, &channels))
		ERR("dmic dev SNDCTL_DSP_CHANNELS error %s\n", strerror(errno));
	else if (ioctl(d->fd, SNDCTL_DSP_SETFMT, &bits))
		ERR("dmic dev SNDCTL_DSP_SETFMT error %s\n", strerror(errno));
	else if (ioctl(d->fd, DMIC_ENABLE_STREAM, 1))
		ERR("dmic dev SNDCTL_EXT_ENABLE_STREAM error %s\n", strerror(errno));
	else
		return 0;
	return close_failed(d);
}

int dsp_dmic_close(struct dsp *d)
{
	return dsp_ai_close(d);
}

int dsp_dmic_set_gain(struct dsp *d, int gain)
{
	return ioctl(d->fd, DMIC_SET_GAIN, gain);
}

int dsp_dmic_enable_aec(struct dsp *d, int *offset)
{
	int on = 1;
	int r = ioctl(d->fd, EXT_ENABLE_AEC, &on);

	if (r) ERR("error:(%s,%d), SNDCTL_EXT_ENABLE_AEC failed.\n", "_dmic_dev_enable_aec", __LINE__);
	return r;
}

int dsp_dmic_disable_aec(struct dsp *d)
{
	int on = 0;
	int r = ioctl(d->fd, EXT_DISABLE_AEC, &on);

	if (r) ERR("error:(%s,%d), SNDCTL_EXT_Disable_AEC failed.\n", "_dmic_dev_disable_aec", __LINE__);
	return r;
}

int dsp_dmic_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts)
{
	struct ai_stream s = { buf, ref, len };

	if (!ioctl(d->fd, DMIC_GET_AI_STREAM, &s)) return s.size;
	ERR("dmic DMIC_GET_AI_STREAM error,%s\n", strerror(errno));
	return -1;
}
#endif

#endif
