/* SPDX-License-Identifier: MIT */
/*
 * Video on the Ingenic A1: decode, scale, JPEG and display.
 *
 * Copyright (c) 2026 OpenIPC
 *
 * Every picture is a struct a1_frame: physically contiguous memory behind a
 * dma-buf, shared between the engines without copies. Frames are reference
 * counted and may outlive the object that made them.
 *
 * Functions return 0 or a negative errno unless they say otherwise. An object
 * is used by one thread at a time; different objects are independent, and
 * a1_frame_ref() and a1_frame_put() may be called from any thread.
 *
 * Kernel side: vdec-a1 (/dev/hantrodec), scaler-a1, jpeg-a1, ingenic-vde and
 * a CMA heap in /dev/dma_heap.
 */
#ifndef A1MEDIA_H
#define A1MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- frames ---- */

enum a1_format {
	A1_NV12,
	A1_XRGB8888,		/* B, G, R, X in memory */
};

#define A1_FRAME_KEY		(1 << 0)	/* decoding can start here */
#define A1_FRAME_DAMAGED	(1 << 1)	/* a reference or data is missing */
#define A1_FRAME_BT601		(1 << 2)	/* else BT.709 */
#define A1_FRAME_FULL_RANGE	(1 << 3)	/* else 16..235 */

/*
 * The picture is width x height pixels at (x, y) in a buffer of `lines` lines
 * of `stride` bytes. NV12 chroma starts at stride * lines. Read only.
 */
struct a1_frame {
	int fd;
	enum a1_format format;
	uint32_t width, height;
	uint32_t x, y;
	uint32_t stride, lines;
	uint32_t size;
	uint32_t flags;
	int64_t pts;
};

/* 16x16 to 4096x4096, even for NV12 */
int a1_frame_alloc(struct a1_frame **frame, enum a1_format format,
		   uint32_t width, uint32_t height);
struct a1_frame *a1_frame_ref(struct a1_frame *frame);
void a1_frame_put(struct a1_frame *frame);

/*
 * CPU access. plane[0] is the first pixel of the picture, plane[1] its first
 * chroma pair or NULL. Unmap before an engine uses the frame again.
 */
int a1_frame_map(struct a1_frame *frame, bool write, uint8_t *plane[2]);
void a1_frame_unmap(struct a1_frame *frame);

/* ---- decoder ---- */

enum a1_codec {
	A1_H264,		/* 8 bit 4:2:0, frames only, no FMO/ASO */
	A1_H265,		/* Main */
};

/* Output in decoding order at once: for streams without reordering */
#define A1_DEC_LOW_DELAY	(1 << 0)
/*
 * Go on with a core whose ID is not known. The registers may then be somewhere
 * else, and the core may write to wrong addresses. Without it a1_dec_open()
 * says so on stderr and returns -EOPNOTSUPP.
 */
#define A1_DEC_ANY_CORE		(1 << 1)

struct a1_dec_config {
	enum a1_codec codec;
	unsigned int flags;
	/* larger pictures are refused; 0 means 4096x2304 */
	uint32_t max_width, max_height;
	/* frames the caller may hold on to, 0 means 4, at most 16 */
	unsigned int frames;
	/* bytes of contiguous memory this stream may take, 0 means no limit */
	size_t max_memory;
};

struct a1_dec;

int a1_dec_open(struct a1_dec **dec, const struct a1_dec_config *config);
void a1_dec_close(struct a1_dec *dec);

/*
 * Decode one access unit: Annex B, with its parameter sets, and with all
 * slices of the picture. Waits for the hardware. The stream is not trusted.
 *
 *  -EAGAIN      nothing was consumed: take or put frames, then call again
 *  -EBADMSG     something in it was broken and skipped
 *  -EOPNOTSUPP  it uses a feature or size that cannot be decoded
 *  -ENOMEM, -EIO, -ETIMEDOUT  the picture is lost
 *
 * After any of them the next access unit can be passed on. Decoding starts,
 * and restarts after a loss of the sequence, at a random access picture.
 */
int a1_dec_decode(struct a1_dec *dec, const void *data, size_t size,
		  int64_t pts);

/* No more input: let every waiting frame out. Starts anew at a key picture. */
void a1_dec_flush(struct a1_dec *dec);

/* The next frame in output order, or NULL. The caller puts it. */
struct a1_frame *a1_dec_get_frame(struct a1_dec *dec);

/*
 * The length of the first access unit in a byte stream, 0 if it is not
 * complete yet. With `eof` the rest of the data is the last one.
 */
size_t a1_au_length(enum a1_codec codec, const void *data, size_t size,
		    bool eof);

/* ---- scaler ---- */

struct a1_scaler;

/* Scales and converts to this format and size, into `frames` own frames */
int a1_scaler_open(struct a1_scaler **scaler, enum a1_format format,
		   uint32_t width, uint32_t height, unsigned int frames);
void a1_scaler_close(struct a1_scaler *scaler);

/*
 * The size and format of `in` may change from call to call. NV12 to either
 * format, XRGB8888 to XRGB8888. -EAGAIN: all the scaler's frames are held.
 */
int a1_scaler_run(struct a1_scaler *scaler, const struct a1_frame *in,
		  struct a1_frame **out);

/* ---- JPEG encoder ---- */

struct a1_jpeg;

int a1_jpeg_open(struct a1_jpeg **jpeg);
void a1_jpeg_close(struct a1_jpeg *jpeg);

/*
 * NV12, quality 1 to 100. *data belongs to the encoder and is valid until its
 * next call. JPEG has no 16..235 pictures, and the engine takes only pictures
 * without borders: any other frame is copied by the CPU first. BT.709 is not
 * converted, so viewers show such a picture with slightly different colours.
 */
int a1_jpeg_encode(struct a1_jpeg *jpeg, struct a1_frame *frame, int quality,
		   const void **data, size_t *size);

/* ---- display ---- */

#define A1_DISPLAY_WINDOWS	28

enum a1_output { A1_OUTPUT_ANY, A1_OUTPUT_HDMI, A1_OUTPUT_VGA };

struct a1_display;

/* width and height 0: the monitor's preferred mode */
int a1_display_open(struct a1_display **display, enum a1_output output,
		    uint32_t width, uint32_t height);
/*
 * For a program with planes of its own, such as a GUI over the video: on its
 * open DRM device, which must be the master. Its GUI, cursor and PIP planes
 * stay as they are, the console is turned off. With A1_OUTPUT_ANY and width and
 * height 0 the mode stays too, if there is one.
 * Turns on universal planes and atomic for fd, which stays the caller's. Frames
 * put into windows may not have open GEM handles on it.
 */
int a1_display_open_fd(struct a1_display **display, int fd,
		       enum a1_output output, uint32_t width, uint32_t height);
void a1_display_close(struct a1_display *display);
void a1_display_size(const struct a1_display *display, uint32_t *width,
		     uint32_t *height);

/*
 * Put an NV12 frame into a window from the next commit on, NULL to remove it.
 * The engine reads the frame in place and does not scale, so what is past
 * the screen's edge is cut off. Windows may not overlap and positions are even.
 * The engine has one colour conversion, so all windows are shown with the
 * A1_FRAME_BT601 and A1_FRAME_FULL_RANGE of the lowest one in use.
 */
int a1_display_set(struct a1_display *display, unsigned int window,
		   struct a1_frame *frame, uint32_t x, uint32_t y);

/* Show the windows as set, all at one vertical blank, and wait for it */
int a1_display_commit(struct a1_display *display);

#ifdef __cplusplus
}
#endif

#endif
