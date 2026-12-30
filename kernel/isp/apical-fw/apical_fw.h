/*
 * The ISP firmware of T10, T20 and T30: the firmware's state, the numbers of
 * its events and what its parts share.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __APICAL_FW_H__
#define __APICAL_FW_H__

#include <linux/kernel.h>
#include <linux/types.h>

#include <apical-isp/apical.h>
#include <apical-isp/apical_types.h>
#include <apical-isp/apical_configuration.h>
#include <apical-isp/apical_math.h>
#include <apical-isp/system_interrupts.h>
#include "system_semaphore.h"

struct apical_isp;
struct apical_fw;

/* tx-isp-core.c: lets the interrupt line event tell of the ISP's signal id */
void system_program_interrupt_event(uint8_t event, uint8_t id);

/*
 * The firmware is a set of state machines.  An interrupt or a machine that
 * changes its state raises an event; apical_fw_process(), in the firmware's
 * thread, takes the events from the queue and shows each to all machines.
 */
enum apical_event {
	EVENT_AWB_RESULT_READY		= 0,	/* AWB has new gains; nobody listens */
	EVENT_AE_STATS_READY		= 1,	/* the AE histogram was read */
	EVENT_ANTIFLICKER_UPDATE	= 2,	/* cmos: the frame rate limits changed */
	EVENT_SENSOR_REINIT		= 3,	/* another resolution was asked for */
	EVENT_AWB_STATS_READY		= 4,	/* the AWB statistics were read */
	EVENT_CMOS_FRAME		= 5,	/* cmos counts it; nobody raises it */
	EVENT_CROP_DONE			= 6,	/* nobody raises it */
	EVENT_CROP_CHANGED		= 7,
	EVENT_EXPOSURE_CHANGED		= 8,	/* there is a new exposure target */
	EVENT_FLASH_REQUEST		= 9,
	EVENT_FLASH_DONE		= 10,
	EVENT_FRAME_END			= 11,
	EVENT_SENSOR_BLACK_UPDATED	= 12,	/* nobody listens */
	EVENT_DIS_STATS_READY		= 13,
	EVENT_SENSOR_CALIBRATE		= 14,	/* nobody raises it */
	EVENT_SENSOR_NOT_READY		= 15,	/* the machines stop */
	EVENT_SENSOR_READY		= 16,	/* the machines start */
	EVENT_SENSOR_SW_INIT		= 17,
	EVENT_SHARPENING_READY		= 18,	/* nobody listens */
	EVENT_CMOS_GAINS_UPDATED	= 19,	/* iridix follows the gains */
	EVENT_SHARPENING_UPDATE		= 20,	/* nobody raises it */
};

/* A ring of bytes; it is empty when head == tail. */
struct apical_loop_buffer {
	s32 head;				/* the next byte to write */
	s32 tail;				/* the next byte to read */
	u8 *data;
	s32 size;
};

struct apical_event_queue {
	struct apical_loop_buffer buf;
	u8 data[APICAL_EVENT_QUEUE_SIZE];
};

/*
 * Every machine is a struct <name>_fsm that begins with these four members, by
 * these names:
 *
 *	struct apical_isp *isp;		where it is embedded
 *	u32 state;
 *	u32 irq_mask;			interrupts it waits for, once each
 *	u32 repeat_irq_mask;		those that stay in irq_mask
 */
#include "sensor_fsm.h"
#include "cmos_fsm.h"
#include "defect_pixel_fsm.h"
#include "ae_balanced_fsm.h"
#include "awb_mesh_NBP_fsm.h"
#include "color_matrix_fsm.h"
#include "iridix_hist_fsm.h"
#include "noise_reduction_fsm.h"
#include "sharpening_fsm.h"
#include "flash_fsm.h"
#include "crop_fsm.h"
#include "general_fsm.h"
#include "dis_fsm.h"
#include "matrix_yuv_fsm.h"

/* One picture pipeline.  Offsets and sizes are checked in apical_fw.c. */
struct apical_isp {
	u32 index;				/* 0: there is one */
	struct apical_fw *fw;
	u32 reserved;				/* unused */
	struct sensor_fsm sensor;		/*    12 */
	struct cmos_fsm cmos;			/*   256 */
	struct defect_pixel_fsm defect_pixel;	/*   744 */
	struct AE_fsm ae;			/*   776 */
	struct AWB_fsm awb;			/*  1864 */
	struct color_matrix_fsm color_matrix;	/*  3816 */
	struct iridix_fsm iridix;		/*  4052 */
	struct noise_reduction_fsm noise_reduction; /* 4080 */
	struct sharpening_fsm sharpening;	/*  4116 */
	struct flash_fsm flash;			/*  5244 */
	struct crop_fsm crop;			/*  5280 */
	struct general_fsm general;		/*  5352 */
	struct dis_fsm dis;			/*  5420 */
	struct matrix_yuv_fsm matrix_yuv;	/* 11636 */
	u32 reserved2[14];			/* 11884: unused */
	struct apical_event_queue events;	/* 11940 */
} __aligned(8);					/* 12216; AE has 64-bit sums */

struct apical_fw {
	u32 current_isp;			/* the pipeline being served: 0 */
	s32 irq_nesting;	/* not 0: in an interrupt, or they are off */
	u32 frame_count;			/* frames that began; nobody reads it */
	sem_t wakeup;				/* there are new events */
	u8 initialized;
	/* the frame end interrupt writes the top bypass of this module once */
	u8 mirror_pending;			/* 17 */
	u8 mirror;				/* 18 */
#ifdef CONFIG_SOC_T30
	u8 temper_recursion_limit;		/* 19, T30 */
#endif
	u8 flip;				/* 19, T30: 20 */
	struct apical_isp isp;			/*    24 */
};						/* 12240 */

/* The ISP's interrupt off and on again; not when it is off already. */
static inline void apical_fw_lock(struct apical_fw *fw)
{
	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
}

static inline void apical_fw_unlock(struct apical_fw *fw)
{
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

/* apical.c */
struct apical_fw *apical_get_fw(void);
void init_stab(void);

/* apical_fw.c */
void apical_fw_init(struct apical_fw *fw);
void apical_fw_interrupts_init(struct apical_fw *fw);
void apical_fw_process(struct apical_fw *fw);
void apical_fw_raise_event(struct apical_fw *fw, int event);
void apical_isp_raise_event(struct apical_isp *isp, int event);
u32 apical_get_current_isp_index(void);
void load_isp_sequence(u8 group);

/* apical_isp.c */
void apical_isp_init(struct apical_isp *isp);
void apical_isp_process_events(struct apical_isp *isp, int max_events);
void apical_isp_process_interrupt(struct apical_isp *isp, u8 irq);

/* apical_event_queue.c: apical_event_queue_pop() returns < 0 when it is empty */
void apical_event_queue_push(struct apical_event_queue *queue, int event);
int apical_event_queue_pop(struct apical_event_queue *queue);

/* apical_loop_buf.c */
void apical_loop_buffer_init(struct apical_loop_buffer *buf, u8 *data, int size);
u8 apical_loop_buffer_read_u8(struct apical_loop_buffer *buf, int pos);
int apical_loop_buffer_write_u8(struct apical_loop_buffer *buf, int pos, u8 sample);

/* apical_wdr_fs.c */
void apical_wdr_fs_isp_setup(u16 black_level);

/* apical_command_api_impl.c */
void apical_api_init_idx_array(void);

/*
 * What every machine has.  apical_isp_process_interrupt() calls the interrupt
 * handler only of those listed second.
 */
#define APICAL_FSM_PROTOTYPES(name)					\
	void name##_fsm_clear(struct name##_fsm *fsm);			\
	void name##_fsm_switch_state(struct name##_fsm *fsm, u32 state); \
	void name##_fsm_process_state(struct name##_fsm *fsm);		\
	u8 name##_fsm_process_event(struct name##_fsm *fsm, int event);	\
	void name##_request_interrupt(struct name##_fsm *fsm, u32 mask)
#define APICAL_FSM_IRQ_PROTOTYPE(name)					\
	void name##_fsm_process_interrupt(struct name##_fsm *fsm, u8 irq)

APICAL_FSM_PROTOTYPES(sensor);
APICAL_FSM_PROTOTYPES(cmos);
APICAL_FSM_PROTOTYPES(defect_pixel);
APICAL_FSM_PROTOTYPES(AE);
APICAL_FSM_PROTOTYPES(AWB);
APICAL_FSM_PROTOTYPES(color_matrix);
APICAL_FSM_PROTOTYPES(iridix);
APICAL_FSM_PROTOTYPES(noise_reduction);
APICAL_FSM_PROTOTYPES(sharpening);
APICAL_FSM_PROTOTYPES(flash);
APICAL_FSM_PROTOTYPES(crop);
APICAL_FSM_PROTOTYPES(general);
APICAL_FSM_PROTOTYPES(dis);
APICAL_FSM_PROTOTYPES(matrix_yuv);

APICAL_FSM_IRQ_PROTOTYPE(cmos);
APICAL_FSM_IRQ_PROTOTYPE(AE);
APICAL_FSM_IRQ_PROTOTYPE(AWB);
APICAL_FSM_IRQ_PROTOTYPE(color_matrix);
APICAL_FSM_IRQ_PROTOTYPE(iridix);
APICAL_FSM_IRQ_PROTOTYPE(crop);
APICAL_FSM_IRQ_PROTOTYPE(general);
APICAL_FSM_IRQ_PROTOTYPE(dis);

/* the machines' functions that apical.c calls */
void cmos_set_exposure_target(struct cmos_fsm *cmos, s32 exposure_log2, u32 exposure_ratio);
void crop_resolution_changed(struct crop_fsm *crop);
void matrix_yuv_coefft_write_to_hardware(struct matrix_yuv_fsm *yuv);

#endif /* __APICAL_FW_H__ */
