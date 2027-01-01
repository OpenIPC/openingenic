/*
 *  Copyright (c) 2012 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/* Not in WebRTC: selection and settings of Ingenic's changes to the echo canceller. */

#ifndef WEBRTC_MODULES_AUDIO_PROCESSING_AEC_AEC_INGENIC_H_
#define WEBRTC_MODULES_AUDIO_PROCESSING_AEC_AEC_INGENIC_H_

/*
 * AEC_GENERATION         1: T10, T20, T21, T30; 2: T23, T31, T40, T41
 * AEC_T30                the later form of generation 1: other messages, more suppression from band 21 on
 * AEC_COMFORT_NOISE      comfort noise is added as in WebRTC
 * AEC_LIMIT_COHERENCE    the coherences are limited to 1
 * AEC_NEAR_BY_FAR_POWER  the gain for near-end speech depends on the far-end power of each band
 */
#if defined(SOC_T10) || defined(SOC_T20) || defined(SOC_T21) || defined(SOC_T30)
#define AEC_GENERATION 1
#elif defined(SOC_T23) || defined(SOC_T31) || defined(SOC_T40) || defined(SOC_T41)
#define AEC_GENERATION 2
#else
#error "no chip selected"
#endif

#if defined(SOC_T30)
#define AEC_T30 1
#else
#define AEC_T30 0
#endif

#if defined(SOC_T30) || defined(SOC_T31) || defined(SOC_T40)
#define AEC_COMFORT_NOISE 1
#else
#define AEC_COMFORT_NOISE 0
#endif

#if defined(SOC_T23) || defined(SOC_T41)
#define AEC_LIMIT_COHERENCE 1
#else
#define AEC_LIMIT_COHERENCE 0
#endif

#if defined(SOC_T40)
#define AEC_NEAR_BY_FAR_POWER 1
#else
#define AEC_NEAR_BY_FAR_POWER 0
#endif

enum { AEC_BANDS = 65 };

/* Settings that WebRTC does not have. */
typedef struct {
  int aec_mode;             /* which messages are printed; 3: no suppression */
  int dtd_enable;           /* double-talk detection */
  int dtd_band;             /* band that it looks at */
  float dtd_dx_ratio;       /* near against far power */
  float dtd_pow_thd;        /* least near power */
  float safe_suppression;   /* exponent of the suppression */
#if AEC_GENERATION == 2
  int suppression_mode;
  float far_pow_thd;        /* less is no far-end speech */
  float mu_min, mu_decay;   /* step size of the filter */
  float cor_thd[4];         /* coherences that begin and end near-end speech */
  int log_interval;         /* blocks */
  int restrain_center, restrain_wide; /* bands with other suppression */
  float restrain_factor;
#endif
} AecIngenicConfig;

#endif  /* WEBRTC_MODULES_AUDIO_PROCESSING_AEC_AEC_INGENIC_H_ */
