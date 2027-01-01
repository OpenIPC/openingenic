/* SPDX-License-Identifier: MIT */
/* What the audio part of each chip's libimp has. Build with -DCHIP_T31 etc. */
#ifndef CHIP_H
#define CHIP_H

#if defined CHIP_T31 || defined CHIP_T23 || defined CHIP_T40 || defined CHIP_T41
#define GEN2 1			/* rework of 2020: HPF cutoff, debug commands */
#else
#define GEN2 0
#endif

/* Second kernel interface: one ioctl sets the format, stereo input. */
#if defined CHIP_T23 || defined CHIP_T40 || defined CHIP_T41
#define OSS3 1
#else
#define OSS3 0
#endif

/* The volume structure of the kernel has two gains on T40 and T41. */
#if defined CHIP_T40 || defined CHIP_T41
#define VOLUME_SIDES 2
#define HAVE_DGAIN 1
#else
#define VOLUME_SIDES 1
#define HAVE_DGAIN 0
#endif

/* Later libraries: howling suppression, effects from a profile, kernel time stamps. */
#if defined CHIP_T23 || defined CHIP_T41
#define GEN3 1
#else
#define GEN3 0
#endif

/* A second control of the microphone gain. */
#if defined CHIP_T21 || defined CHIP_T31
#define HAVE_ALC 1
#else
#define HAVE_ALC 0
#endif

/* The path of webrtc_profile.ini can be set. */
#if defined CHIP_T31 || GEN3
#define HAVE_INIPATH 1
#else
#define HAVE_INIPATH 0
#endif

#if defined CHIP_T30 || defined CHIP_T31 || defined CHIP_T40 || defined CHIP_T41
#define HAVE_DMIC 1
#else
#define HAVE_DMIC 0
#endif

/*
 * T30's driver always delivers four microphones, the attributes say one
 * channel. Others deliver as many as the attributes say.
 */
#ifdef CHIP_T30
#define MAX_DMIC 1
#define DMIC_MICS(chn_cnt) 4
#else
#define MAX_DMIC 4
#define DMIC_MICS(chn_cnt) (chn_cnt)
#endif

#endif
