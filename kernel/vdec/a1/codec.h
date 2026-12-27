/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _A1_CODEC_H
#define _A1_CODEC_H

/* the VC8000D and the JPEG engine may only run one at a time */
int a1_codec_claim(void);
void a1_codec_release(void);

#endif
