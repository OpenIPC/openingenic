/*
 * One picture pipeline: its state machines, their events and interrupts.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

/*
 * All machines, in the order in which they are started and see the events.
 * M(name of the functions, member, state to start with)
 */
#define FOR_ALL_FSMS(M)							\
	M(sensor,		sensor,		SENSOR_STATE_HW_INIT)	\
	M(cmos,			cmos,		CMOS_STATE_INIT)	\
	M(defect_pixel,		defect_pixel,	0)			\
	M(AE,			ae,		AE_STATE_INIT)		\
	M(AWB,			awb,		0)			\
	M(color_matrix,		color_matrix,	0)			\
	M(iridix,		iridix,		0)			\
	M(noise_reduction,	noise_reduction, 2)			\
	M(sharpening,		sharpening,	0)			\
	M(flash,		flash,		0)			\
	M(crop,			crop,		4)			\
	M(general,		general,	0)			\
	M(dis,			dis,		0)			\
	M(matrix_yuv,		matrix_yuv,	0)

/* those with an interrupt handler */
#define FOR_ALL_IRQ_FSMS(M)						\
	M(cmos,		cmos)						\
	M(AE,		ae)						\
	M(AWB,		awb)						\
	M(color_matrix,	color_matrix)					\
	M(iridix,	iridix)						\
	M(crop,		crop)						\
	M(general,	general)					\
	M(dis,		dis)

/*
 * The state before the first one: any that the first differs from, or
 * *_fsm_switch_state() would do nothing.
 */
static void set_first_states(struct apical_isp *isp)
{
	isp->sensor.state = 7;
	isp->cmos.state = 9;
	isp->defect_pixel.state = 4;
	isp->ae.state = 6;
	isp->awb.state = 12;
	isp->color_matrix.state = 4;
	isp->iridix.state = 4;
	isp->noise_reduction.state = 3;
	isp->sharpening.state = 5;
	isp->flash.state = 4;
	isp->crop.state = 5;
	isp->general.state = 2;
	isp->dis.state = 5;
	isp->matrix_yuv.state = 4;
}

void apical_isp_init(struct apical_isp *isp)
{
	apical_loop_buffer_init(&isp->events.buf, isp->events.data, sizeof(isp->events.data));
	set_first_states(isp);

#define CLEAR(name, member, first_state)				\
	isp->member.isp = isp;						\
	name##_fsm_clear(&isp->member);
#define START(name, member, first_state)				\
	name##_fsm_switch_state(&isp->member, first_state);
#define RUN(name, member, first_state)					\
	name##_fsm_process_state(&isp->member);

	FOR_ALL_FSMS(CLEAR)
	FOR_ALL_FSMS(START)
	FOR_ALL_FSMS(RUN)
}

/* Did any machine do something with the event? */
static u8 process_event(struct apical_isp *isp, int event)
{
	u8 used = 0;

#define SHOW(name, member, first_state)					\
	used |= name##_fsm_process_event(&isp->member, event);

	FOR_ALL_FSMS(SHOW)
	return used;
}

/*
 * Until the queue is empty or max_events events were used; what they raise is
 * in the queue too.  0: no limit.
 */
void apical_isp_process_events(struct apical_isp *isp, int max_events)
{
	int used = 0, event;

	for (;;) {
		apical_fw_lock(isp->fw);
		event = apical_event_queue_pop(&isp->events);
		apical_fw_unlock(isp->fw);
		if (event < 0)
			return;

		if (process_event(isp, event) && max_events > 0 &&
		    ++used >= max_events)
			return;
	}
}

/* Is the machine waiting for the interrupt?  Not again, if it was only once. */
static bool take_irq(u32 *irq_mask, u32 repeat_irq_mask, u32 irq_bit)
{
	if (!(*irq_mask & irq_bit))
		return false;
	*irq_mask &= ~irq_bit | repeat_irq_mask;
	return true;
}

void apical_isp_process_interrupt(struct apical_isp *isp, u8 irq)
{
	u32 irq_bit = APICAL_IRQ_MASK(irq);

#define SHOW_IRQ(name, member)						\
	if (take_irq(&isp->member.irq_mask, isp->member.repeat_irq_mask, irq_bit)) \
		name##_fsm_process_interrupt(&isp->member, irq);

	FOR_ALL_IRQ_FSMS(SHOW_IRQ)
}
