// SPDX-License-Identifier: MIT
/*
 * Registers and interrupts of the AVPU through /dev/avpu.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include "avpu_cmd.h"
#include "avpu_core.h"

struct avpu_reg {
	uint32_t id, value;
};
#define AVPU_UNBLOCK	_IO('q', 1)
#define AVPU_WRITE_REG	_IOWR('q', 10, struct avpu_reg)
#define AVPU_READ_REG	_IOWR('q', 11, struct avpu_reg)
#define AVPU_WAIT_IRQ	_IOWR('q', 12, int)

struct board {
	AL_TIpCtrl ip;
	int fd;
	AL_THREAD thread;
	AL_MUTEX mutex;			/* handlers */
	bool stop;
	struct {
		AL_PFN_IpCtrl_CallBack fn;
		void *user;
		bool ignore;		/* was registered once, so an interrupt that comes late is no news */
	} irq[AVPU_IRQ_COUNT];
};

static void write_reg(AL_TIpCtrl *ip, uint32_t reg, uint32_t value)
{
	struct avpu_reg r = { reg, value };

	if (ioctl(((struct board *)ip)->fd, AVPU_WRITE_REG, &r) < 0)
		perror("IOCTL failed with ");
}

static uint32_t read_reg(AL_TIpCtrl *ip, uint32_t reg)
{
	struct avpu_reg r = { reg, 0 };

	if (ioctl(((struct board *)ip)->fd, AVPU_READ_REG, &r) < 0)
		perror("IOCTL failed with ");
	return r.value;
}

static void register_callback(AL_TIpCtrl *ip, AL_PFN_IpCtrl_CallBack fn, void *user, uint8_t irq)
{
	struct board *b = (struct board *)ip;

	if (irq >= AVPU_IRQ_COUNT)	/* the original writes behind its table */
		return;
	Rtos_GetMutex(b->mutex);
	b->irq[irq].fn = fn;
	b->irq[irq].user = user;
	if (!fn)
		b->irq[irq].ignore = true;
	Rtos_ReleaseMutex(b->mutex);
}

static void *irq_thread(void *arg)
{
	struct board *b = arg;
	unsigned n;

	for (;;) {
		n = -1;
		if (ioctl(b->fd, AVPU_WAIT_IRQ, &n) == -1) {
			if (errno != EINTR) {
				perror("IOCTL0 failed with ");
				break;
			}
			/* AVPU_UNBLOCK ends the wait like this, but so does a signal, after which
			 * the original takes no more interrupts */
			if (__atomic_load_n(&b->stop, __ATOMIC_ACQUIRE))
				break;
			continue;
		}
		if (n >= AVPU_IRQ_COUNT) {
			fprintf(stderr, "Got %d, No interrupt to handle\n", n);
			break;
		}
		Rtos_GetMutex(b->mutex);
		if (b->irq[n].fn)
			b->irq[n].fn(b->irq[n].user);
		else if (!b->irq[n].ignore)
			fprintf(stderr, "Interrupt %d doesn't have an handler, signaling it was caught and returning\n", n);
		Rtos_ReleaseMutex(b->mutex);
	}
	return NULL;
}

static void destroy(AL_TIpCtrl *ip)
{
	struct board *b = (struct board *)ip;

	__atomic_store_n(&b->stop, true, __ATOMIC_RELEASE);
	ioctl(b->fd, AVPU_UNBLOCK, 0);
	Rtos_JoinThread(b->thread);
	Rtos_DeleteThread(b->thread);
	Rtos_DeleteMutex(b->mutex);
	AL_DevicePool_Close(b->fd);
	free(b);
}

static const AL_TIpCtrlVtable board_vtable = { destroy, read_reg, write_reg, register_callback };

AL_TIpCtrl *AL_Board_Create(const char *device)
{
	struct board *b = calloc(1, sizeof *b);

	if (!b)
		return NULL;
	b->ip.vtable = &board_vtable;
	b->fd = AL_DevicePool_Open(device);
	if (b->fd < 0)
		goto fail_open;
	b->mutex = Rtos_CreateMutex();
	if (!b->mutex)
		goto fail_mutex;
	b->thread = Rtos_CreateThread(irq_thread, b);
	if (!b->thread)
		goto fail_thread;
	return &b->ip;

fail_thread:
	Rtos_DeleteMutex(b->mutex);
fail_mutex:
	AL_DevicePool_Close(b->fd);
fail_open:
	free(b);
	return NULL;
}

void AL_Board_Destroy(AL_TIpCtrl *ip)
{
	read_reg(ip, AVPU_REG_ID);	/* the original leaks everything if this is not AVPU_ID */
	destroy(ip);
}

/* the line number in the first message is the original's */
#if ENC_T41
#define LINE	11
#define RESULT(x)
void ShowBoardInfo(AL_TIpCtrl *ip)
#else
#define LINE	10
#define RESULT(x)	(x)
int ShowBoardInformation(AL_TIpCtrl *ip)
#endif
{
	uint32_t id;

	if (!ip) {
		fprintf(stderr, "---- %s(%d):ipCtrl is null ----\n", __func__, LINE);
		return RESULT(AL_ERROR);
	}
	id = ip->vtable->pfnReadRegister(ip, AVPU_REG_ID);
	fprintf(stderr, "---- FPGA board is ready ----\n");
	fprintf(stderr, "  Board UID : %X\n", ip->vtable->pfnReadRegister(ip, AVPU_REG_UID));
	fprintf(stderr, "  Board HW ID : %X\n", id);
	fprintf(stderr, "  Board rev.  : %X\n", ip->vtable->pfnReadRegister(ip, AVPU_REG_REV));
	fprintf(stderr, "  Board date  : %X\n", ip->vtable->pfnReadRegister(ip, AVPU_REG_DATE));
	fprintf(stderr, "-----------------------------\n");
	if (id != AVPU_ID)
		fprintf(stderr, "Error: Board ID mismatch: %X instead of %X\n", id, AVPU_ID);
	return RESULT(AL_SUCCESS);
}
