/* SPDX-License-Identifier: MIT */
#ifndef AUDIO_COMMON_H
#define AUDIO_COMMON_H

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* Scale samples: 8 bit unsigned or 16 bit signed, saturated. */
void _audio_set_volume(const void *in, void *out, int len, int bits, double vol);
/* -30..120, half a dB for each step, 60 is unity, -30 is silence. */
double volume_factor(int vol);
int clampi(int x, int lo, int hi);

/* The time ms from now, for one wait. */
struct timespec deadline(int ms);

/*
 * Wait for cond at most 5 seconds.
 * fix: loops took one deadline for all rounds. Once it had passed they no
 * longer slept, and logged at full speed for as long as the driver blocked.
 */
int wait_5s(pthread_cond_t *cond, pthread_mutex_t *lock);

/*
 * Wait until a thread has set *flag or has ended; late() logs each round.
 * fix: -1 when it does not answer within WAIT_ROUNDS rounds. It may still
 * write to the buffers then, so the caller must keep them.
 */
enum { WAIT_ROUNDS = 3 };
int wait_thread(pthread_cond_t *cond, pthread_mutex_t *lock,
	const int *running, const int *flag, void (*late)(void));

extern void *g_lib_audioProcess_handle;
int init_audioProcess_library(const char *file);
int deinit_audioProcess_library(void);
/* An enabled effect keeps the library open. */
void audioProcess_ref(void);
void audioProcess_unref(void);

/* Which devices are enabled; the last one to go closes the library. */
extern struct audio_dev_info { unsigned char ai, ao; } g_audio_dev_info;
void audioProcess_release(unsigned char *self, unsigned char *other);

/* Debug: write the next frames to files before and after processing. */
struct pcm_dump {
	const char *src_name, *dst_name;
	FILE *src, *dst;
	volatile int frames;
};
/* The command of the debug shell; its first argument is the frame count. */
int pcm_dump_cmd(struct pcm_dump *d, void *arg);
void pcm_dump_write(struct pcm_dump *d, const void *buf, int len, int processed);
void pcm_dump_next(struct pcm_dump *d);
/* Finish a reply of the debug shell. */
char *impdbg_text(void *arg);
void impdbg_done(void *arg, int len);

#endif
