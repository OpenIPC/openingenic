/* SPDX-License-Identifier: MIT */
/*
 * /dev/dsp, the character device of the audio driver. There are two versions
 * of its interface: dsp_oss2.c (up to T31) and dsp_oss3.c (T23, T40, T41).
 * All functions return 0 or -1, some the result of the ioctl.
 */
#ifndef DSP_H
#define DSP_H

#include <stdint.h>
#include "imp_dmic.h"

struct dsp {
	int fd;
	int channels;
};

/* Microphone */
int dsp_ai_open(struct dsp *d, IMPAudioIOAttr *attr);
int dsp_ai_close(struct dsp *d);
int dsp_ai_set_gain(struct dsp *d, int gain);
int dsp_ai_enable_aec(struct dsp *d, int *offset);
int dsp_ai_disable_aec(struct dsp *d);
/*
 * Read one frame, and the speaker signal of the same time when ref is given.
 * Returns the length or -1. ts is set if the kernel gives a time stamp.
 */
int dsp_ai_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts);

/* Speaker */
int dsp_ao_open(struct dsp *d, IMPAudioIOAttr *attr);
int dsp_ao_close(struct dsp *d);
int dsp_ao_set_gain(struct dsp *d, int gain);
int dsp_ao_write(struct dsp *d, void *buf, int len);
int dsp_ao_clear(struct dsp *d);
int dsp_ao_sync(struct dsp *d);

#if HAVE_DMIC
/* Digital microphones */
int dsp_dmic_open(struct dsp *d, IMPDmicAttr *attr);
int dsp_dmic_close(struct dsp *d);
int dsp_dmic_set_gain(struct dsp *d, int gain);
int dsp_dmic_enable_aec(struct dsp *d, int *offset);
int dsp_dmic_disable_aec(struct dsp *d);
int dsp_dmic_read(struct dsp *d, void *buf, void *ref, int len, int64_t *ts);
#endif

#if HAVE_DGAIN
int dsp_ai_set_dgain(struct dsp *d, int gain);
int dsp_ao_set_dgain(struct dsp *d, int gain);
#endif

#endif
