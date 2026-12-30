/*
 * The ISP firmware: its start, its interrupts and its events.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_custom_initialization.h"
#include "apical_sbus_isp.h"
#include "sensor_init.h"

/*
 * The interrupt lines: which signal of the ISP comes on each.  Nothing is
 * programmed for the line of the frame buffer for WDR.
 */
#define ISP_SIGNAL_DS2_WRITTEN	1
#define ISP_SIGNAL_AWB_STATS	9
#define ISP_SIGNAL_AE_STATS	11
#define ISP_SIGNAL_FR_WRITTEN	14
#define ISP_SIGNAL_DS_WRITTEN	15
#define ISP_SIGNAL_FRAME_END	23
#define ISP_SIGNAL_FRAME_START	24

#define EVENTS_PER_CALL		ISP_PROCESS_NUM_EVENTS_QUANT
#define WAIT_MS			10

#ifdef CONFIG_SOC_T30
/* After a flip, temper mixes in as little of the older frames as it can, for: */
#define FLIP_TEMPER_FRAMES	180

static u8 temper_delay;
#endif

/* ------------------------------ interrupts ------------------------------ */

static void show_interrupt(struct apical_fw *fw, u8 irq)
{
	u32 current_isp = fw->current_isp;

	fw->current_isp = 0;
	apical_isp_process_interrupt(&fw->isp, irq);
	fw->current_isp = current_isp;
}

/* Shows it to the machines, unless the firmware is frozen. */
static void process_interrupt(struct apical_fw *fw, u8 irq)
{
	if (!stab.global_freeze_firmware)
		show_interrupt(fw, irq);
}

/* also when the firmware is frozen */
static void apical_interrupt_frame_start(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	show_interrupt(fw, APICAL_IRQ_FRAME_START);
	fw->frame_count++;
	fw->irq_nesting--;
}

static void apical_interrupt_ae_stats(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_AE_STATS);
	fw->irq_nesting--;
}

static void apical_interrupt_awb_stats(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_AWB_STATS);
	fw->irq_nesting--;
}

static void apical_interrupt_frame_buffer_fr(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_FRAME_WRITER_FR);
	fw->irq_nesting--;
}

static void apical_interrupt_frame_buffer_ds(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_FRAME_WRITER_DS);
	fw->irq_nesting--;
}

static void apical_interrupt_frame_buffer_ds2(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_FRAME_WRITER_DS2);
	fw->irq_nesting--;
}

static void apical_interrupt_fpga_frame_wdr(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_FPGA_WDR_BUF);
	fw->irq_nesting--;
}

/* A flip that was asked for takes effect between two frames. */
static void apply_mirror(struct apical_fw *fw)
{
	if (fw->mirror_pending == 1) {
		fw->mirror_pending = 0;
		apical_isp_top_bypass_mirror_write(!fw->mirror);
#ifdef CONFIG_SOC_T30
		temper_delay = FLIP_TEMPER_FRAMES;
#endif
	}
#ifdef CONFIG_SOC_T30
	if (temper_delay && --temper_delay == 0)
		apical_isp_temper_recursion_limit_write(fw->temper_recursion_limit);
#endif
}

static void apical_interrupt_frame_end(void *ptr)
{
	struct apical_fw *fw = ptr;

	fw->irq_nesting++;
	process_interrupt(fw, APICAL_IRQ_FRAME_END);
	apical_fw_raise_event(fw, EVENT_FRAME_END);
	apply_mirror(fw);
	fw->irq_nesting--;
}

void apical_fw_interrupts_init(struct apical_fw *fw)
{
	static const struct {
		u8 irq;
		u8 signal;
		system_interrupt_handler_t handler;
	} lines[] = {
		{ APICAL_IRQ_FRAME_START, ISP_SIGNAL_FRAME_START, apical_interrupt_frame_start },
		{ APICAL_IRQ_FRAME_END, ISP_SIGNAL_FRAME_END, apical_interrupt_frame_end },
		{ APICAL_IRQ_AE_STATS, ISP_SIGNAL_AE_STATS, apical_interrupt_ae_stats },
		{ APICAL_IRQ_AWB_STATS, ISP_SIGNAL_AWB_STATS, apical_interrupt_awb_stats },
		{ APICAL_IRQ_FRAME_WRITER_FR, ISP_SIGNAL_FR_WRITTEN, apical_interrupt_frame_buffer_fr },
		{ APICAL_IRQ_FRAME_WRITER_DS, ISP_SIGNAL_DS_WRITTEN, apical_interrupt_frame_buffer_ds },
		{ APICAL_IRQ_FRAME_WRITER_DS2, ISP_SIGNAL_DS2_WRITTEN, apical_interrupt_frame_buffer_ds2 },
	};
	int i;

	system_init_interrupt();
	fw->irq_nesting = 0;

	for (i = 0; i < ARRAY_SIZE(lines); i++) {
		system_program_interrupt_event(lines[i].irq, lines[i].signal);
		system_set_interrupt_handler(lines[i].irq, lines[i].handler, fw);
	}
	system_set_interrupt_handler(APICAL_IRQ_FPGA_WDR_BUF, apical_interrupt_fpga_frame_wdr, fw);
}

/* -------------------------------- events -------------------------------- */

void apical_fw_raise_event(struct apical_fw *fw, int event)
{
	if (stab.global_freeze_firmware)
		return;

	apical_fw_lock(fw);
	apical_event_queue_push(&fw->isp.events, event);
	apical_fw_unlock(fw);
	raise_semaphore(&fw->wakeup);
}

void apical_isp_raise_event(struct apical_isp *isp, int event)
{
	if (stab.global_freeze_firmware)
		return;

	apical_fw_lock(isp->fw);
	apical_event_queue_push(&isp->events, event);
	apical_fw_unlock(isp->fw);
	raise_semaphore(&isp->fw->wakeup);
}

u32 apical_get_current_isp_index(void)
{
	return apical_get_fw()->current_isp;
}

/* One pass of the firmware's thread. */
void apical_fw_process(struct apical_fw *fw)
{
	if (!stab.global_freeze_firmware && fw->initialized == 1) {
		fw->current_isp = 0;
		apical_isp_process_events(&fw->isp, EVENTS_PER_CALL);
	}
	wait_semaphore(&fw->wakeup, WAIT_MS);
}

/* --------------------------------- start -------------------------------- */

/* One group of the customer's registers of the ISP. */
void load_isp_sequence(u8 group)
{
	const char *sequence;
	apical_sbus_t bus;

	apical_sbus_isp_init(&bus);
	bus.mask = V4L2_SBUS_MASK_SAMPLE_8BITS | V4L2_SBUS_MASK_SAMPLE_16BITS |
		   V4L2_SBUS_MASK_SAMPLE_32BITS | V4L2_SBUS_MASK_ADDR_32BITS |
		   V4L2_SBUS_MASK_ADDR_STEP_32BITS;

	sequence = (const char *)apical_custom_sequence();
	if (sequence)
		sensor_load_binary_sequence(&bus, sequence, group);
}

/* The layout is not used from outside; a change should be on purpose, though. */
static void check_layout(void)
{
#define CHECK(member, offset, size)					\
	BUILD_BUG_ON(offsetof(struct apical_isp, member) != (offset) ||	\
		     sizeof(((struct apical_isp *)0)->member) != (size))

	CHECK(sensor, 12, 244);
	CHECK(cmos, 256, 488);
	CHECK(defect_pixel, 744, 32);
	CHECK(ae, 776, 1088);
	CHECK(awb, 1864, 1952);
	CHECK(color_matrix, 3816, 236);
	CHECK(iridix, 4052, 28);
	CHECK(noise_reduction, 4080, 36);
	CHECK(sharpening, 4116, 1128);
	CHECK(flash, 5244, 36);
	CHECK(crop, 5280, 72);
	CHECK(general, 5352, 68);
	CHECK(dis, 5420, 6216);
	CHECK(matrix_yuv, 11636, 248);
	CHECK(events, 11940, 272);
	BUILD_BUG_ON(offsetof(struct apical_fw, isp) != 24);
	BUILD_BUG_ON(sizeof(struct apical_fw) != 12240);
}

void apical_fw_init(struct apical_fw *fw)
{
	/* the original allocated another one, and lost it, at every start */
	sem_t wakeup = fw->wakeup;

	check_layout();

	memset(fw, 0, sizeof(*fw));
	fw->wakeup = wakeup;
	if (!fw->wakeup.psem)
		init_semaphore(&fw->wakeup);
	apical_fw_interrupts_init(fw);

	/* the interrupt stays off until all machines have started */
	fw->irq_nesting = 1;
	fw->current_isp = 0;
	fw->isp.index = 0;
	fw->isp.fw = fw;
	apical_isp_init(&fw->isp);
	fw->isp.sensor.reserved3 = 30;
	fw->irq_nesting = 0;
	system_hw_interrupts_enable();
	fw->initialized = 1;

	apical_isp_top_global_fsm_reset_write(1);
	apical_isp_top_global_fsm_reset_write(0);
}
