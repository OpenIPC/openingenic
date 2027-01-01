/*
 * The test picture generator and the marks it can draw into the picture (tstp).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define TSTP_BASE	0x60000
#define TSTP_MARK_CTRL	0x30
#define TSTP_MARK1	0x50	/* up to 0x90 */
#define TSTP_MARK2	0xa0	/* up to 0xa8 */
#define TSTP_REG_NUM	43

#define TSTP_LINE_NUM	16

struct tisp_tstp_par {
	u16 pattern[34];
	u16 mark_en;
	u16 mark1_en;
	u16 mark2_en;
	u16 blend[2];
	u16 mark1_x[TSTP_LINE_NUM];	/* vertical lines */
	u16 mark1_y[TSTP_LINE_NUM];	/* horizontal lines */
	u16 mark1_colour;
	u16 mark2_pos[4];
	u16 mark2_colour;
};

/* where each of the parameters goes to; those of one register follow each other */
static const struct {
	u8 reg;
	u8 shift;
	u8 bits;
} tstp_field[] = {
	{ 0x00, 0, 16 }, { 0x00, 16, 16 },
	{ 0x04, 0, 4 }, { 0x04, 4, 4 }, { 0x04, 8, 4 }, { 0x04, 12, 1 },
	{ 0x04, 16, 3 }, { 0x04, 20, 3 }, { 0x04, 24, 1 },
	{ 0x08, 0, 8 }, { 0x08, 8, 8 }, { 0x08, 16, 8 }, { 0x08, 24, 8 },
	{ 0x0c, 0, 8 }, { 0x0c, 8, 8 }, { 0x0c, 16, 8 }, { 0x0c, 24, 8 },
	{ 0x10, 0, 16 }, { 0x10, 16, 16 },
	{ 0x14, 0, 4 }, { 0x14, 8, 4 }, { 0x14, 12, 1 }, { 0x14, 16, 3 }, { 0x14, 20, 3 },
	{ 0x20, 0, 16 }, { 0x20, 16, 16 },
	{ 0x24, 0, 4 }, { 0x24, 8, 4 }, { 0x24, 12, 1 }, { 0x24, 16, 3 }, { 0x24, 20, 3 },
	{ 0x28, 0, 1 }, { 0x28, 4, 2 }, { 0x28, 8, 2 },
	{ 0x30, 0, 1 }, { 0x30, 4, 1 }, { 0x30, 8, 1 },
	{ 0x40, 0, 3 }, { 0x40, 4, 2 },
	{ 0x50, 0, 16 }, { 0x50, 16, 16 }, { 0x54, 0, 16 }, { 0x54, 16, 16 },
	{ 0x58, 0, 16 }, { 0x58, 16, 16 }, { 0x5c, 0, 16 }, { 0x5c, 16, 16 },
	{ 0x60, 0, 16 }, { 0x60, 16, 16 }, { 0x64, 0, 16 }, { 0x64, 16, 16 },
	{ 0x68, 0, 16 }, { 0x68, 16, 16 }, { 0x6c, 0, 16 }, { 0x6c, 16, 16 },
	{ 0x70, 0, 16 }, { 0x70, 16, 16 }, { 0x74, 0, 16 }, { 0x74, 16, 16 },
	{ 0x78, 0, 16 }, { 0x78, 16, 16 }, { 0x7c, 0, 16 }, { 0x7c, 16, 16 },
	{ 0x80, 0, 16 }, { 0x80, 16, 16 }, { 0x84, 0, 16 }, { 0x84, 16, 16 },
	{ 0x88, 0, 16 }, { 0x88, 16, 16 }, { 0x8c, 0, 16 }, { 0x8c, 16, 16 },
	{ 0x90, 0, 2 },
	{ 0xa0, 0, 16 }, { 0xa0, 16, 16 }, { 0xa4, 0, 16 }, { 0xa4, 16, 16 },
	{ 0xa8, 0, 2 },
};

static struct tisp_tstp_par *main_tstp;

int tisp_tstp_pm_get_regsize(int dev, u32 *num)
{
	*num += TSTP_REG_NUM;

	return 0;
}

int tisp_tstp_pm_resume(int dev)
{
	return 0;
}

int tisp_tstp_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, TSTP_BASE, TSTP_BASE + (TSTP_REG_NUM - 1) * 4);

	return 0;
}

/* writes the registers from first to last */
static void tstp_write(u32 first, u32 last)
{
	const u16 *par = (const u16 *)main_tstp;
	u32 value = 0, reg;
	int i;

	BUILD_BUG_ON(ARRAY_SIZE(tstp_field) * 2 != sizeof(struct tisp_tstp_par));

	for (i = 0; i < ARRAY_SIZE(tstp_field); i++) {
		reg = tstp_field[i].reg;
		value |= (par[i] & ((1 << tstp_field[i].bits) - 1)) << tstp_field[i].shift;
		if (i + 1 < ARRAY_SIZE(tstp_field) && tstp_field[i + 1].reg == reg)
			continue;
		if (reg >= first && reg <= last)
			system_reg_write(TSTP_BASE + reg, value);
		value = 0;
	}
}

void tisp_tstp_reg_cfg(void)
{
	tstp_write(0, TSTP_MARK2 + 8);
}

static void tstp_set_lines(u16 *dst, const u16 *src, u32 num)
{
	u32 i;

	/* more than there is room for would overwrite what follows */
	for (i = 0; i < TSTP_LINE_NUM; i++)
		dst[i] = i < num ? src[i] : 0;
}

/* vertical lines at x[], horizontal ones at y[] */
int tisp_tstp_mark1_func(u16 enable, u16 colour, u32 x_num, const u16 *x, u32 y_num, const u16 *y)
{
	struct tisp_tstp_par *par = main_tstp;

	if (!par)
		return -1;

	par->mark1_colour = colour;
	par->mark1_en = enable;
	tstp_set_lines(par->mark1_x, x, x_num);
	tstp_set_lines(par->mark1_y, y, y_num);
	tstp_write(TSTP_MARK_CTRL, TSTP_MARK_CTRL);
	tstp_write(TSTP_MARK1, TSTP_MARK1 + 0x40);

	return 0;
}

int tisp_tstp_mark2_func(u16 enable, u16 colour, u16 pos0, u16 pos1, u16 pos2, u16 pos3)
{
	struct tisp_tstp_par *par = main_tstp;

	if (!par)
		return -1;

	par->mark2_en = enable;
	par->mark2_pos[0] = pos0;
	par->mark2_pos[1] = pos1;
	par->mark2_pos[2] = pos2;
	par->mark2_pos[3] = pos3;
	par->mark2_colour = colour;
	tstp_write(TSTP_MARK_CTRL, TSTP_MARK_CTRL);
	tstp_write(TSTP_MARK2, TSTP_MARK2 + 8);

	return 0;
}

int tisp_tstp_init(int dev)
{
	main_tstp = private_vmalloc(sizeof(*main_tstp));
	if (!main_tstp) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(main_tstp, 0, sizeof(*main_tstp));
	tisp_tstp_reg_cfg();

	tpm_cb[TISP_PM_TSTP].get_regsize = tisp_tstp_pm_get_regsize;
	tpm_cb[TISP_PM_TSTP].suspend = tisp_tstp_pm_suspend;
	tpm_cb[TISP_PM_TSTP].resume = tisp_tstp_pm_resume;

	return 0;
}

int tisp_tstp_deinit(int dev)
{
	if (main_tstp) {
		private_vfree(main_tstp);
		main_tstp = NULL;
	}
	colour_pm_clear(TISP_PM_TSTP);

	return 0;
}

int tisp_tstp_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, main_tstp, sizeof(*main_tstp));
	*size = sizeof(*main_tstp);

	return 0;
}

int tisp_tstp_param_array_set(int dev, const void *buf)
{
	memcpy(main_tstp, buf, sizeof(*main_tstp));
	tisp_tstp_reg_cfg();

	return 0;
}
