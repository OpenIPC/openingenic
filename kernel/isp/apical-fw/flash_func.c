/*
 * The ISP firmware of T10, T20 and T30: the LED flash.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_calibrations.h>
#include <apical-isp/apical_flash_timer_config.h>
#include "apical_command_api.h"

#include "apical_fw.h"

#define FLASH_SETTLE_STEPS	16
#define FLASH_LAST_STEP		6

/* how long AWB takes to believe in another light source, in frames */
#define AWB_WAIT_DEFAULT	15
#define AWB_SWITCH_DEFAULT	35

static void write_to_flash_output_port(u16 on)
{
	apical_flash_timer_flash_timer_output1_sources_write(on);
}

void flash_initialize(struct flash_fsm *flash)
{
	flash->mode = FLASH_DISABLE;
	apical_flash_timer_flash_timer_output0_sources_write(0);
	apical_flash_timer_flash_timer_output0_polarity_write(0);
	apical_flash_timer_flash_timer_output1_sources_write(0);
	apical_flash_timer_flash_timer_output1_polarity_write(0);
	apical_flash_timer_flash_timer_output2_sources_write(0);
	apical_flash_timer_flash_timer_output2_polarity_write(0);
	apical_flash_timer_flash_timer_output3_sources_write(0);
	apical_flash_timer_flash_timer_output3_polarity_write(0);
	apical_flash_timer_flash_timer_output4_sources_write(0);
	apical_flash_timer_flash_timer_output4_polarity_write(0);
	apical_flash_timer_flash_timer_output5_sources_write(0);
	apical_flash_timer_flash_timer_output5_polarity_write(0);
	apical_flash_timer_flash_timer_output6_sources_write(0);
	apical_flash_timer_flash_timer_output6_polarity_write(0);
	apical_flash_timer_flash_timer_output7_sources_write(0);
	apical_flash_timer_flash_timer_output7_polarity_write(0);
}

/* Move a manual AWB gain towards the flash's, by weight / 256. */
static u8 flash_blend_gain(u8 gain, u32 table, int weight)
{
	return gain + ((_GET_UCHAR_PTR(table)[0] - gain) * weight >> 8);
}

/*
 * A single flash, one step for each new exposure: light it, wait until the
 * exposure is stable, set the white balance by how much the flash changed the
 * exposure, keep that for some frames and put everything back.
 */
static void flash_single_step(struct flash_fsm *flash)
{
	struct apical_isp *isp = flash->isp;
	s32 exposure = isp->ae.exposure_log2;
	int change, drift, weight;

	if (flash->step == 0) {
		flash->step = 1;
		flash->exposure_without = exposure;
		stab.global_manual_awb = 1;
		isp->awb.light_source_frames_switch = 1;
		isp->awb.light_source_frames_wait = 1;
		write_to_flash_output_port(1);
		flash->steps = 0;
	} else if (flash->step == 1) {
		change = abs(exposure - flash->exposure_without);
		drift = abs(flash->exposure_last - exposure);
		/* steps does not count here: this waits as long as it takes */
		if (drift <= change / 1000 || flash->steps >= FLASH_SETTLE_STEPS) {
			weight = min((change << 8) / 400000, 256);
			stab.global_awb_red_gain = flash_blend_gain(stab.global_awb_red_gain,
						_CALIBRATION_FLASH_RG, weight);
			stab.global_awb_blue_gain = flash_blend_gain(stab.global_awb_blue_gain,
						_CALIBRATION_FLASH_BG, weight);
			flash->step = 2;
		}
	} else if (flash->step < FLASH_LAST_STEP) {
		flash->steps++;
		flash->step++;
	} else {
		stab.global_manual_awb = 0;
		flash->step = 0;
		isp->awb.light_source_frames_switch = AWB_SWITCH_DEFAULT;
		isp->awb.light_source_frames_wait = AWB_WAIT_DEFAULT;
		apical_isp_raise_event(isp, EVENT_FLASH_DONE);
		write_to_flash_output_port(0);
	}
	flash->exposure_last = isp->ae.exposure_log2;
}

void flash_processing(struct flash_fsm *flash)
{
	if (flash->mode == FLASH_MODE1)
		flash_single_step(flash);
	else
		write_to_flash_output_port(flash->mode == FLASH_CONTINUOUS);
}
