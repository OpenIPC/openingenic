/*
 * The ISP firmware of T10, T20 and T30: crop windows and downscalers of the outputs.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_i_hfilt1_mem_config.h>
#include <apical-isp/apical_i_hfilt2_mem_config.h>
#include <apical-isp/apical_i_vfilt1_mem_config.h>
#include <apical-isp/apical_i_vfilt2_mem_config.h>
#include <apical-isp/apical_isp_config.h>

#include "apical_fw.h"

/*
 * The scalers' filters: 4 sets of 32 phases, 8 signed taps of a phase in two
 * words; 64 is one.  Set 0 is for a ratio below 1.5, set 3 from 3 on.
 */
#define SCALER_FILTER_SIZE	(4 * 32 * 2)
#define SCALER_LAST_SET		3

static const u32 h_filter[SCALER_FILTER_SIZE] = {
	/* set 0 */
	0x27f70200, 0x0002f727, 0x29f70200, 0x0002f824,
	0x2cf70200, 0x0002f821, 0x2ef70200, 0x0002f91e,
	0x30f70200, 0x0002f91c, 0x33f70200, 0x0001fa19,
	0x35f70200, 0x0001fa17, 0x37f70200, 0x0001fb14,
	0x39f70200, 0x0001fc11, 0x3af80200, 0x0001fc0f,
	0x3bf90200, 0x0001fd0c, 0x3cfa0200, 0x0001fd0a,
	0x3efb0100, 0x0000fe08, 0x3efc0100, 0x0000ff06,
	0x3ffd0100, 0x0000ff04, 0x40fe0000, 0x00000002,
	0x40000000, 0x00000000, 0x40020000, 0x000000fe,
	0x3f04ff00, 0x000001fd, 0x3e06ff00, 0x000001fc,
	0x3e08fe00, 0x000001fb, 0x3c0afd01, 0x000002fa,
	0x3b0cfd01, 0x000002f9, 0x3a0ffc01, 0x000002f8,
	0x3911fc01, 0x000002f7, 0x3714fb01, 0x000002f7,
	0x3517fa01, 0x000002f7, 0x3319fa01, 0x000002f7,
	0x301cf902, 0x000002f7, 0x2e1ef902, 0x000002f7,
	0x2c21f802, 0x000002f7, 0x2924f802, 0x000002f7,
	/* set 1 */
	0x25fbfd05, 0x00fdfb26, 0x27fcfc05, 0x00fefa24,
	0x28fdfc05, 0x00fef923, 0x29fefb05, 0x00fff921,
	0x29fffb06, 0x00fff820, 0x2a00fa06, 0x0000f81e,
	0x2b01fa06, 0x0000f71d, 0x2b02f906, 0x0001f71c,
	0x2c03f906, 0x0001f71a, 0x2d04f806, 0x0002f619,
	0x2d06f806, 0x0002f617, 0x2d07f806, 0x0003f615,
	0x2f08f705, 0x0003f614, 0x2f09f705, 0x0004f612,
	0x2f0bf705, 0x0004f610, 0x2f0df605, 0x0004f60f,
	0x2f0df605, 0x0005f60e, 0x2f0ff604, 0x0005f60d,
	0x2f10f604, 0x0005f70b, 0x2f12f604, 0x0005f709,
	0x2f14f603, 0x0005f708, 0x2d15f603, 0x0006f807,
	0x2d17f602, 0x0006f806, 0x2d19f602, 0x0006f804,
	0x2c1af701, 0x0006f903, 0x2b1cf701, 0x0006f902,
	0x2b1df700, 0x0006fa01, 0x2a1ef800, 0x0006fa00,
	0x2920f8ff, 0x0006fbff, 0x2921f9ff, 0x0005fbfe,
	0x2823f9fe, 0x0005fcfd, 0x2724fafe, 0x0005fcfc,
	/* set 2 */
	0x1e0afafc, 0x00fa0a1e, 0x1e0bfafc, 0x00fa091e,
	0x1e0cfbfb, 0x00fa091d, 0x1f0cfbfb, 0x00fa081d,
	0x200dfbfb, 0x00f9071d, 0x200efbfb, 0x00f9071c,
	0x200efcfb, 0x00f9061c, 0x210ffcfa, 0x00f9051c,
	0x2110fcfa, 0x00f9051b, 0x2111fdfa, 0x00f9041a,
	0x2211fdfa, 0x00f9031a, 0x2212fefa, 0x00f90318,
	0x2213fefa, 0x00f90218, 0x2213fff9, 0x00f90218,
	0x2215fff9, 0x00f90117, 0x2215fff9, 0x00f90117,
	0x221600f9, 0x00f90016, 0x221701f9, 0x00f9ff15,
	0x221701f9, 0x00f9ff15, 0x221802f9, 0x00f9ff13,
	0x221802f9, 0x00fafe13, 0x221803f9, 0x00fafe12,
	0x221a03f9, 0x00fafd11, 0x211a04f9, 0x00fafd11,
	0x211b05f9, 0x00fafc10, 0x211c05f9, 0x00fafc0f,
	0x201c06f9, 0x00fbfc0e, 0x201c07f9, 0x00fbfb0e,
	0x201d07f9, 0x00fbfb0d, 0x1f1d08fa, 0x00fbfb0c,
	0x1e1d09fa, 0x00fbfb0c, 0x1e1e09fa, 0x00fcfa0b,
	/* set 3 */
	0x0e0b0602, 0x00060b0e, 0x0e0b0702, 0x00060b0d,
	0x0e0b0702, 0x00060b0d, 0x0e0b0702, 0x00060b0d,
	0x0e0c0702, 0x00060a0d, 0x0e0c0702, 0x00060a0d,
	0x0e0c0703, 0x00050a0d, 0x0e0c0703, 0x00050a0d,
	0x0e0c0703, 0x00050a0d, 0x0e0c0803, 0x0005090d,
	0x0e0c0803, 0x0005090d, 0x0e0c0803, 0x0005090d,
	0x0e0c0803, 0x0005090d, 0x0e0c0804, 0x0004090d,
	0x0e0c0804, 0x0004090d, 0x0e0c0904, 0x0004090c,
	0x0e0c0904, 0x0004090c, 0x0e0c0904, 0x0004090c,
	0x0e0d0904, 0x0004080c, 0x0e0d0904, 0x0004080c,
	0x0e0d0905, 0x0003080c, 0x0e0d0905, 0x0003080c,
	0x0e0d0905, 0x0003080c, 0x0e0d0905, 0x0003080c,
	0x0e0d0a05, 0x0003070c, 0x0e0d0a05, 0x0003070c,
	0x0e0d0a05, 0x0003070c, 0x0e0d0a06, 0x0002070c,
	0x0e0d0a06, 0x0002070c, 0x0e0d0b06, 0x0002070b,
	0x0e0d0b06, 0x0002070b, 0x0e0d0b06, 0x0002070b,
};

static const u32 v_filter[SCALER_FILTER_SIZE] = {
	/* set 0 */
	0x00400000, 0x00000000, 0x0240fe00, 0x00000000,
	0x0340fd01, 0x000000ff, 0x053ffc01, 0x000000ff,
	0x073ffb01, 0x000000fe, 0x093efa01, 0x000000fe,
	0x0c3cf901, 0x000000fe, 0x0e3bf901, 0x000000fd,
	0x1138f801, 0x000001fd, 0x1337f801, 0x000001fc,
	0x1635f801, 0x000001fb, 0x1932f801, 0x000001fb,
	0x1b31f801, 0x000001fa, 0x1e2ef801, 0x000001fa,
	0x212cf801, 0x000001f9, 0x2429f801, 0x000001f9,
	0x2626f901, 0x000001f9, 0x2924f901, 0x000001f8,
	0x2c21f901, 0x000001f8, 0x2e1efa01, 0x000001f8,
	0x311bfa01, 0x000001f8, 0x3219fb01, 0x000001f8,
	0x3516fb01, 0x000001f8, 0x3713fc01, 0x000001f8,
	0x3811fd01, 0x000001f8, 0x3b0efd00, 0x000001f9,
	0x3c0cfe00, 0x000001f9, 0x3e09fe00, 0x000001fa,
	0x3f07fe00, 0x000001fb, 0x3f05ff00, 0x000001fc,
	0x4003ff00, 0x000001fd, 0x40020000, 0x000000fe,
	/* set 1 */
	0x2526fbfd, 0x0005fdfb, 0x2724fafe, 0x0005fcfc,
	0x2823f9fe, 0x0005fcfd, 0x2921f9ff, 0x0005fbfe,
	0x2920f8ff, 0x0006fbff, 0x2a1ef800, 0x0006fa00,
	0x2b1df700, 0x0006fa01, 0x2b1cf701, 0x0006f902,
	0x2c1af701, 0x0006f903, 0x2d19f602, 0x0006f804,
	0x2d17f602, 0x0006f806, 0x2d15f603, 0x0006f807,
	0x2f14f603, 0x0005f708, 0x2f12f604, 0x0005f709,
	0x2f10f604, 0x0005f70b, 0x2f0ff604, 0x0005f60d,
	0x2f0ef605, 0x0005f60d, 0x2f0df605, 0x0004f60f,
	0x2f0bf705, 0x0004f610, 0x2f09f705, 0x0004f612,
	0x2f08f705, 0x0003f614, 0x2d07f806, 0x0003f615,
	0x2d06f806, 0x0002f617, 0x2d04f806, 0x0002f619,
	0x2c03f906, 0x0001f71a, 0x2b02f906, 0x0001f71c,
	0x2b01fa06, 0x0000f71d, 0x2a00fa06, 0x0000f81e,
	0x29fffb06, 0x00fff820, 0x29fefb05, 0x00fff921,
	0x28fdfc05, 0x00fef923, 0x27fcfc05, 0x00fefa24,
	/* set 2 */
	0x1e1e0afa, 0x00fcfa0a, 0x1e1e09fa, 0x00fcfa0b,
	0x1e1d09fa, 0x00fbfb0c, 0x1f1d08fa, 0x00fbfb0c,
	0x201d07f9, 0x00fbfb0d, 0x201c07f9, 0x00fbfb0e,
	0x201c06f9, 0x00fbfc0e, 0x211c05f9, 0x00fafc0f,
	0x211b05f9, 0x00fafc10, 0x211a04f9, 0x00fafd11,
	0x221a03f9, 0x00fafd11, 0x221803f9, 0x00fafe12,
	0x221802f9, 0x00fafe13, 0x221802f9, 0x00f9ff13,
	0x221701f9, 0x00f9ff15, 0x221701f9, 0x00f9ff15,
	0x221600f9, 0x00f90016, 0x2215fff9, 0x00f90117,
	0x2215fff9, 0x00f90117, 0x2213fff9, 0x00f90218,
	0x2213fefa, 0x00f90218, 0x2212fefa, 0x00f90318,
	0x2211fdfa, 0x00f9031a, 0x2111fdfa, 0x00f9041a,
	0x2110fcfa, 0x00f9051b, 0x210ffcfa, 0x00f9051c,
	0x200efcfb, 0x00f9061c, 0x200efbfb, 0x00f9071c,
	0x200dfbfb, 0x00f9071d, 0x1f0cfbfb, 0x00fa081d,
	0x1e0cfbfb, 0x00fa091d, 0x1e0bfafc, 0x00fa091e,
	/* set 3 */
	0x0e0e0b06, 0x0002060b, 0x0e0d0b06, 0x0002070b,
	0x0e0d0b06, 0x0002070b, 0x0e0d0b06, 0x0002070b,
	0x0e0d0a06, 0x0002070c, 0x0e0d0a06, 0x0002070c,
	0x0e0d0a05, 0x0003070c, 0x0e0d0a05, 0x0003070c,
	0x0e0d0a05, 0x0003070c, 0x0e0d0905, 0x0003080c,
	0x0e0d0905, 0x0003080c, 0x0e0d0905, 0x0003080c,
	0x0e0d0905, 0x0003080c, 0x0e0d0904, 0x0004080c,
	0x0e0d0904, 0x0004080c, 0x0e0c0904, 0x0004090c,
	0x0e0c0904, 0x0004090c, 0x0e0c0904, 0x0004090c,
	0x0e0c0804, 0x0004090d, 0x0e0c0804, 0x0004090d,
	0x0e0c0803, 0x0005090d, 0x0e0c0803, 0x0005090d,
	0x0e0c0803, 0x0005090d, 0x0e0c0803, 0x0005090d,
	0x0e0c0703, 0x00050a0d, 0x0e0c0703, 0x00050a0d,
	0x0e0c0703, 0x00050a0d, 0x0e0c0702, 0x00060a0d,
	0x0e0c0702, 0x00060a0d, 0x0e0b0702, 0x00060b0d,
	0x0e0b0702, 0x00060b0d, 0x0e0b0702, 0x00060b0d,
};

/* Move and shrink a window until it fits into the picture. */
static void crop_fit_window(struct crop_window *win, int width, int height)
{
	if (win->xoffset >= width)
		win->xoffset = width - 1;
	if (win->yoffset >= height)
		win->yoffset = height - 1;
	if (win->xoffset + win->xsize > width)
		win->xsize = width - win->xoffset;
	if (win->yoffset + win->ysize > height)
		win->ysize = height - win->yoffset;
}

/* The step from one output pixel to the next: in / out, Q20. */
static u32 scaler_step(u32 in, u32 out)
{
	if (in < 4096)
		return (in << 20) / out;
	return ((in << 18) / out) << 2;
}

static u8 scaler_filter_set(int in, int out)
{
	if (in >= out * 3)
		return SCALER_LAST_SET;
	return in * 2 / out - 2;
}

/* ch is fr, ds1 or ds2, as in the registers' names. */
#define CROP_WRITE_WINDOW(ch, win)					\
	do {								\
		apical_isp_##ch##_crop_start_x_write((win)->xoffset);	\
		apical_isp_##ch##_crop_start_y_write((win)->yoffset);	\
		apical_isp_##ch##_crop_size_x_write((win)->xsize);	\
		apical_isp_##ch##_crop_size_y_write((win)->ysize);	\
	} while (0)

#define CROP_WRITE_SCALER_SIZE(ch, width, height, scaler)		\
	do {								\
		apical_isp_##ch##_scaler_width_write(width);		\
		apical_isp_##ch##_scaler_height_write(height);		\
		apical_isp_##ch##_scaler_owidth_write((scaler)->width);	\
		apical_isp_##ch##_scaler_oheight_write((scaler)->height); \
	} while (0)

#define CROP_WRITE_SCALER_RATIO(ch, in_w, in_h, scaler)			\
	do {								\
		apical_isp_##ch##_scaler_hfilt_tinc_write(		\
			scaler_step(in_w, (scaler)->width));		\
		apical_isp_##ch##_scaler_vfilt_tinc_write(		\
			scaler_step(in_h, (scaler)->height));		\
		apical_isp_##ch##_scaler_hfilt_coefset_write(		\
			scaler_filter_set(in_w, (scaler)->width));	\
		apical_isp_##ch##_scaler_vfilt_coefset_write(		\
			scaler_filter_set(in_h, (scaler)->height));	\
	} while (0)

void _update_ds(struct crop_fsm *crop)
{
	const image_resolution_t *active = &crop->isp->sensor.ctrl.param.active;
	struct crop_scaler *scaler = &crop->ds1_scaler;
	u16 width = active->width, height = active->height;

	if (crop->ds1.enable) {
		crop_fit_window(&crop->ds1, width, height);
		CROP_WRITE_WINDOW(ds1, &crop->ds1);
		width = crop->ds1.xsize;
		height = crop->ds1.ysize;
	}
	apical_isp_ds1_crop_enable_crop_write(crop->ds1.enable);

	if (scaler->enable) {
		scaler->width = min(scaler->width, width);
		scaler->height = min(scaler->height, height);
		CROP_WRITE_SCALER_SIZE(ds1, width, height, scaler);
		if (scaler->width && scaler->height)
			CROP_WRITE_SCALER_RATIO(ds1, width, height, scaler);
		width = scaler->width;
		height = scaler->height;
	}
	crop->ds1_width = width;
	crop->ds1_height = height;
}

void _update_ds2(struct crop_fsm *crop)
{
	const image_resolution_t *active = &crop->isp->sensor.ctrl.param.active;
	struct crop_scaler *scaler = &crop->ds2_scaler;
	u16 width = active->width, height = active->height;

	if (crop->ds2.enable) {
		crop_fit_window(&crop->ds2, width, height);
		CROP_WRITE_WINDOW(ds2, &crop->ds2);
		width = crop->ds2.xsize;
		height = crop->ds2.ysize;
	}
	apical_isp_ds2_crop_enable_crop_write(crop->ds2.enable);

	if (scaler->enable) {
		scaler->width = min(scaler->width, width);
		scaler->height = min(scaler->height, height);
		CROP_WRITE_SCALER_SIZE(ds2, width, height, scaler);
		if (scaler->width && scaler->height)
			CROP_WRITE_SCALER_RATIO(ds2, width, height, scaler);
		width = scaler->width;
		height = scaler->height;
	}
	apical_isp_top_bypass_ds2_scaler_write(!scaler->enable);
	crop->ds2_width = width;
	crop->ds2_height = height;
}

void _update_fr(struct crop_fsm *crop)
{
	const image_resolution_t *active = &crop->isp->sensor.ctrl.param.active;
	u16 width = active->width, height = active->height;

	if (crop->fr.enable) {
		crop_fit_window(&crop->fr, width, height);
		CROP_WRITE_WINDOW(fr, &crop->fr);
		width = crop->fr.xsize;
		height = crop->fr.ysize;
	}
	apical_isp_fr_crop_enable_crop_write(crop->fr.enable);
	crop->fr_width = width;
	crop->fr_height = height;
}

/* After a frame of the full resolution output, if a change is due. */
void crop_fsm_process_interrupt(struct crop_fsm *crop, u8 irq)
{
	if (crop->state != CROP_STATE_UPDATE || irq != APICAL_IRQ_FRAME_WRITER_FR)
		return;
	_update_fr(crop);
	_update_ds(crop);
	_update_ds2(crop);
	apical_isp_raise_event(crop->isp, EVENT_CROP_CHANGED);
}

void crop_resolution_changed(struct crop_fsm *crop)
{
	_update_ds(crop);
	_update_ds2(crop);
	_update_fr(crop);
	apical_isp_raise_event(crop->isp, EVENT_CROP_CHANGED);
}

/* A scaler's filters are written and read back between two resets of it. */
#define CROP_LOAD_FILTERS(ch, n)					\
	do {								\
		int i;							\
									\
		apical_isp_##ch##_scaler_imgrst_write(1);		\
		apical_isp_##ch##_scaler_imgrst_write(0);		\
		for (i = 0; i < SCALER_FILTER_SIZE; i++)		\
			apical_i_hfilt##n##_mem_array_data_write(i, h_filter[i]); \
		for (i = 0; i < SCALER_FILTER_SIZE; i++)		\
			apical_i_vfilt##n##_mem_array_data_write(i, v_filter[i]); \
		for (i = 0; i < SCALER_FILTER_SIZE; i++)		\
			apical_i_hfilt##n##_mem_array_data_read(i);	\
		for (i = 0; i < SCALER_FILTER_SIZE; i++)		\
			apical_i_vfilt##n##_mem_array_data_read(i);	\
		apical_isp_##ch##_scaler_imgrst_write(1);		\
		apical_isp_##ch##_scaler_imgrst_write(0);		\
	} while (0)

void crop_initialize(struct crop_fsm *crop)
{
	u16 height = crop->isp->sensor.ctrl.param.active.height;

	crop->repeat_irq_mask = 1 << APICAL_IRQ_FRAME_WRITER_FR;

	apical_isp_top_bypass_ds1_scaler_write(0);
	CROP_LOAD_FILTERS(ds1, 1);
	apical_isp_top_bypass_ds2_scaler_write(0);
	CROP_LOAD_FILTERS(ds2, 2);

	/* no crop: windows larger than any picture */
	crop->fr.enable = 0;
	crop->fr.xsize = 0xffff;
	crop->fr.ysize = 0xffff;
	crop->ds1.enable = 0;
	crop->ds1.xsize = 0xffff;
	crop->ds1.ysize = 0xffff;
	crop->ds2.enable = 0;
	crop->ds2.xsize = 0xffff;
	crop->ds2.ysize = 0xffff;

	crop->ds1_scaler.width = ISP_DS1_WIDTH;
	crop->ds1_scaler.height = ISP_DS1_HEIGHT;
	crop->ds1_scaler.enable = height > ISP_DS1_HEIGHT;
	crop->ds2_scaler.width = ISP_DS2_WIDTH;
	crop->ds2_scaler.height = ISP_DS2_HEIGHT;
	crop->ds2_scaler.enable = height > ISP_DS2_HEIGHT;

	crop_request_interrupt(crop, crop->repeat_irq_mask);
}
