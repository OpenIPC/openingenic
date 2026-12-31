/* SPDX-License-Identifier: MIT */
/* What h264_enc.c leaves to the chip: h264_chip_t23.c for T21 and T23, others in t20 and t30. */
#ifndef H264_CHIP_H
#define H264_CHIP_H

/* Allocates h->chip and h->mem; sets h->place, h->gop.places and h->luma_size.  -1: there is nothing to free. */
int chip_memory(struct h264_enc *);
void chip_exit(struct h264_enc *);

/* New settings; qp: -1, or of the picture that is to be encoded with them, at least: or more. */
int chip_rc_setup(struct h264_enc *, int qp, int at_least);
/* For the picture h->in, h->gop.  Sets h->qp and h->scene. */
void chip_rc_start(struct h264_enc *);
/* The picture before showed another scene: this one should be an IDR. */
int chip_scene_idr(const struct h264_enc *);

/*
 * Codes the picture, more than once if the rate control wants it.
 * *qp: with which it was coded in the end; h->qp: what the rate control says after it.
 * 0: the stream buffer is ours until vpu_done(), or h->sliced; 1: likewise, but the
 * picture shall be an IDR, see h264_better_idr(); -1: the buffer is not ours.
 */
int chip_run(struct h264_enc *, int *qp);
/* Settings that hold from the next picture on; called with h->set.lock held. */
void chip_settings_picture(struct h264_enc *);
/* Where the reconstruction is */
void chip_picture_out(const struct h264_enc *, struct h264e_picture *);

#endif /* H264_CHIP_H */
