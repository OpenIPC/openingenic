// SPDX-License-Identifier: MIT
/*
 * Control of one encoder core: clock, start, interrupts, status.
 *
 * SPDX-License-Identifier: MIT
 */
#include <assert.h>
#include "avpu_cmd.h"
#include "avpu_core.h"

#define WHOLE_CACHE	0x100000

/* bits of AVPU_CORE_START and AVPU_CORE_RESET */
#define UNIT_JPEG	1
#define UNIT_ENC1	2
#define UNIT_ENC2	8

/* T41 has registers of their own for the second pass: START and BUSY work as for the first */
#define BUSY_ENC1	0x02
#define BUSY_ENC2	0x10

static uint32_t reg_read(AL_TEncCore *c, uint32_t reg)
{
	return c->pIpCtrl->vtable->pfnReadRegister(c->pIpCtrl, reg);
}

static void reg_write(AL_TEncCore *c, uint32_t reg, uint32_t value)
{
	c->pIpCtrl->vtable->pfnWriteRegister(c->pIpCtrl, reg, value);
}

static void irq_handler(AL_TEncCore *c, int irq, AL_PFN_IpCtrl_CallBack fn, void *user)
{
	c->pIpCtrl->vtable->pfnRegisterCallBack(c->pIpCtrl, fn, user, irq);
}

static void enc1_done(void *arg)
{
	AL_TEncCore *c = arg;

	if (c->tCallBack.pfnEnd)
		c->tCallBack.pfnEnd(c->tCallBack.pUser, c->uId, AVPU_ENC1);
}

static void enc2_done(void *arg)
{
	AL_TEncCore *c = arg;

	if (c->tCallBack.pfnEnd)
		c->tCallBack.pfnEnd(c->tCallBack.pUser, c->uId, AVPU_ENC2);
}

static void write_clock(AL_TEncCore *c, uint32_t mode)
{
	uint32_t reg = AVPU_CORE(c->uNum) + AVPU_CORE_CLOCK;

	reg_write(c, reg, (reg_read(c, reg) & ~3u) | mode);
}

static void set_clock(AL_TEncCore *c, uint32_t on)
{
	Rtos_GetMutex(*c->pMutex);
	write_clock(c, on);
	Rtos_ReleaseMutex(*c->pMutex);
}

#if ENC_T41
void AL_EncCore_SetGC(AL_TEncCore *c, const int32_t *modules, int count, bool on)
{
	int i;

	for (i = 0; i < count; i++) {
		assert(modules[i] == 0);
		set_clock(c, on);
	}
}

void AL_EncCore_TurnOnGC(AL_TEncCore *c, const int32_t *modules, int count)
{
	AL_EncCore_SetGC(c, modules, count, true);
}

void AL_EncCore_TurnOffGC(AL_TEncCore *c, const int32_t *modules, int count)
{
	AL_EncCore_SetGC(c, modules, count, false);
}

static void reset_unit(AL_TEncCore *c)
{
	write_clock(c, 2);
	reg_write(c, AVPU_CORE(c->uNum) + AVPU_CORE_RESET, 1);
	write_clock(c, 0);
}

void AL_EncCore_Reset(AL_TEncCore *c)
{
	reset_unit(c);
	reg_write(c, AVPU_REG_CORE_ON, 1u << (c->uNum + 16));
}
#else
void AL_EncCore_TurnOnGC(AL_TEncCore *c, const AL_TModuleArray *modules)
{
	if (!AL_ModuleArray_IsEmpty(modules))
		set_clock(c, 1);
}

void AL_EncCore_TurnOffGC(AL_TEncCore *c, const AL_TModuleArray *modules)
{
	if (!AL_ModuleArray_IsEmpty(modules))
		set_clock(c, 0);
}

/* there is no memory to switch; T40 still waits for whoever holds the registers */
static void wait_mutex(AL_TEncCore *c)
{
#if ENC_T40
	Rtos_GetMutex(*c->pMutex);
	Rtos_ReleaseMutex(*c->pMutex);
#endif
}

void AL_EncCore_TurnOnRAM(AL_TEncCore *c, int codec, int cores, int first, int second)
{
	(void)codec, (void)cores, (void)first, (void)second;
	wait_mutex(c);
}

void AL_EncCore_TurnOffRAM(AL_TEncCore *c, int codec, int cores, int first, int second)
{
	(void)codec, (void)cores, (void)first, (void)second;
	wait_mutex(c);
}

void AL_EncCore_Reset(AL_TEncCore *c)
{
	uint32_t reg = AVPU_CORE(c->uNum) + AVPU_CORE_RESET;

	reg_write(c, reg, 1);
	reg_write(c, reg, 2);
	reg_write(c, reg, 4);
}
#endif

static void init(AL_TEncCore *c, const AL_TEncCoreCallBack *cb, AL_TIpCtrl *ip, uint8_t id, uint8_t num, AL_MUTEX *mutex)
{
	c->pIpCtrl = ip;
	c->uNum = num;
	c->uId = id;
	c->tCallBack = *cb;
	c->pMutex = mutex;
}

void AL_EncJpegCore_Init(AL_TEncCore *c, const AL_TEncCoreCallBack *cb, AL_TIpCtrl *ip, uint8_t id, uint8_t num, AL_MUTEX *mutex)
{
	init(c, cb, ip, id, num, mutex);
	irq_handler(c, AVPU_IRQ_ENC1(num), enc1_done, c);
	c->iModules[0] = 4;
	c->iNumModules = 1;
}

void AL_EncCore_Init(AL_TEncCore *c, const AL_TEncCoreCallBack *cb, AL_TIpCtrl *ip, uint8_t num, AL_MUTEX *mutex)
{
	init(c, cb, ip, num, num, mutex);
	irq_handler(c, AVPU_IRQ_ENC1(num), enc1_done, c);
	irq_handler(c, AVPU_IRQ_ENC2(num), enc2_done, c);
#if ENC_T41
	reg_write(c, AVPU_REG_CORE_ON, 1u << (num + 16));
	reg_write(c, AVPU_CORE(num) + AVPU_CORE_RESET, 2);
	reset_unit(c);
#else
	AL_EncCore_Reset(c);
#endif
	reg_write(c, AVPU_REG_IRQ_PEND, 0xffffff);
#if ENC_T31
	reg_write(c, AVPU_REG_R54, 0x80);
#endif
	c->iModules[0] = 1;
	c->iModules[1] = 0;
	c->iNumModules = 2;
}

void AL_EncCore_Deinit(AL_TEncCore *c)
{
	irq_handler(c, AVPU_IRQ_ENC1(c->uNum), NULL, NULL);
	irq_handler(c, AVPU_IRQ_ENC2(c->uNum), NULL, NULL);
}

static uint32_t core_read(AL_TEncCore *c, uint32_t reg)
{
	return reg_read(c, AVPU_CORE(c->uNum) + reg);
}

static bool is_busy(AL_TEncCore *c, int pass)
{
#if ENC_T41
	return core_read(c, AVPU_CORE_BUSY + (pass == AVPU_ENC2 ? AVPU_CORE_ENC2 : 0)) & BUSY_ENC1;
#else
	return core_read(c, AVPU_CORE_BUSY) & (pass == AVPU_ENC2 ? BUSY_ENC2 : BUSY_ENC1);
#endif
}

static void check_idle(AL_TEncCore *c, int pass)
{
	bool running = is_busy(c, pass);

	assert(!running);
	(void)running;
}

#if !ENC_T31
/* the limit is far beyond any picture: what finds a hang is a sum of QP that stands still */
#define MANY_CHECKS	0x7fffffff

static void expect1(AL_TEncCore *c)
{
	c->iChecksLeft1 = MANY_CHECKS;
	c->uLastSumQP = ENC_T41 ? 0xffffffff : 0;	/* T40: a first sum of 0 counts as a hang */
}

static void expect2(AL_TEncCore *c)
{
	c->iChecksLeft2 = MANY_CHECKS;
}

/* T41 reads the registers whether the clock runs or not */
static void gate_clock(AL_TEncCore *c, uint32_t on)
{
#if ENC_T40
	set_clock(c, on);
#endif
}

bool AL_EncCore_CheckEncodingHang(AL_TEncCore *c, AL_TModule *hung)
{
	uint32_t sum, last = c->uLastSumQP;
	bool busy;

	gate_clock(c, 1);
	busy = is_busy(c, AVPU_ENC1);
	sum = core_read(c, AVPU_CORE_SUM_QP) & 0xfffffff;
	gate_clock(c, 0);
	if (busy) {
		c->uLastSumQP = sum;
		if (--c->iChecksLeft1 < 0 || sum == last) {
			hung->iCore = c->uId;
			hung->iModule = AVPU_ENC1;
			return true;
		}
	}
	gate_clock(c, 1);
	busy = is_busy(c, AVPU_ENC2);
	gate_clock(c, 0);
	if (busy && --c->iChecksLeft2 < 0) {
		hung->iCore = c->uId;
		hung->iModule = AVPU_ENC2;
		return true;
	}
	return false;
}

void AL_EncWatchdog_Enable(void)
{
}

void AL_EncWatchdog_Disable(void)
{
}
#else
static void expect1(AL_TEncCore *c) { (void)c; }
static void expect2(AL_TEncCore *c) { (void)c; }
#endif

#if ENC_T41
static void wait_registers(AL_MUTEX *mutex)
{
	Rtos_GetMutex(*mutex);
	Rtos_ReleaseMutex(*mutex);
}

void AL_EncWatchdog_Restart(AL_MUTEX *mutex)
{
	wait_registers(mutex);
}

void AL_EncWatchdog_Stop(AL_MUTEX *mutex)
{
	wait_registers(mutex);
}
#endif

#if ENC_T40
void AL_EncWatchdog_Launch(AL_MUTEX *mutex, AL_TIpCtrl *ip)
{
	(void)ip;
	Rtos_GetMutex(*mutex);
	Rtos_ReleaseMutex(*mutex);
}
#else
#define AL_EncWatchdog_Launch(mutex, ip)
#endif

#if !ENC_T41
static void start(AL_TEncCore *c, AL_PADDR cmd, uint32_t unit)
{
	reg_write(c, AVPU_CORE(c->uNum) + AVPU_CORE_CMD, cmd);
	reg_write(c, AVPU_CORE(c->uNum) + AVPU_CORE_START, unit);
}

void AL_EncCore_Encode1(AL_TEncCore *c, AL_PADDR cmd1, uint32_t *cmd1_virt, AL_PADDR cmd2, uint32_t *cmd2_virt)
{
	(void)cmd2_virt;
	if (cmd2)
		check_idle(c, AVPU_ENC2);
	c->pCmdEnc1 = cmd1_virt;
	check_idle(c, AVPU_ENC1);
	expect1(c);
	Rtos_FlushCacheMemory(cmd1_virt, WHOLE_CACHE);
	assert(cmd1);
	start(c, cmd1, UNIT_ENC1);
	if (cmd2)
		start(c, cmd2, UNIT_ENC2);
	AL_EncWatchdog_Launch(c->pMutex, c->pIpCtrl);
}

void AL_EncCore_Encode2(AL_TEncCore *c, AL_PADDR cmd2, uint32_t *cmd2_virt)
{
	c->pCmdEnc2 = cmd2_virt;
	check_idle(c, AVPU_ENC2);
	expect2(c);
	start(c, cmd2, UNIT_ENC2);
	AL_EncWatchdog_Launch(c->pMutex, c->pIpCtrl);
}

void AL_EncCore_EncodeJpeg(AL_TEncCore *c, uint32_t *regs)
{
	uint32_t base = AVPU_CORE(c->uNum);
	int i;

	Rtos_FlushCacheMemory(regs, WHOLE_CACHE);
	Rtos_GetMutex(*c->pMutex);
	reg_write(c, base + AVPU_CORE_RESET, 1);
	for (i = 0; i < JPG_WORDS; i++)
		reg_write(c, base + i * 4, regs[i]);
	expect1(c);
	reg_write(c, base + AVPU_CORE_START, UNIT_JPEG);
	Rtos_ReleaseMutex(*c->pMutex);
}
#else
static void write_address(AL_TEncCore *c, uint32_t reg, AL_PADDR addr)
{
	reg_write(c, reg + 4, addr >> 32);
	reg_write(c, reg, addr);
}

static void prepare(AL_TEncCore *c, uint32_t base, AL_PADDR cmd)
{
	uint32_t reg = base + AVPU_CORE_STRIDE;

	write_address(c, base + AVPU_CORE_CMD, cmd);
	write_address(c, base + AVPU_CORE_STATUS, cmd + AVPU_STATUS_OFFSET);
	reg_write(c, reg, (reg_read(c, reg) & 0xffff0000) | AVPU_CMD_SIZE);
	reg_write(c, reg, (reg_read(c, reg) & 0xffff) | AVPU_CMD_SIZE << 16);
}

static void call_hooks(AL_TEncCore *c)
{
	struct avpu_start_hooks *h = c->pHooks;

	if (h && h->pfnB)
		h->pfnB(h);
	if (h && h->pfnA)
		h->pfnA(h);
}

static void start1(AL_TEncCore *c, AL_PADDR cmd)
{
	expect1(c);
	prepare(c, AVPU_CORE(c->uNum), cmd);
	call_hooks(c);
	reg_write(c, AVPU_CORE(c->uNum) + AVPU_CORE_START, UNIT_ENC1);
}

static void start2(AL_TEncCore *c, AL_PADDR cmd)
{
	uint32_t base = AVPU_CORE(c->uNum) + AVPU_CORE_ENC2;

	expect2(c);
	prepare(c, base, cmd + AVPU_ENC2_OFFSET);
	reg_write(c, base + AVPU_CORE_START, UNIT_ENC1);
}

void AL_EncCore_Encode1(AL_TEncCore *c, AL_PADDR cmd1, uint32_t *cmd1_virt, AL_PADDR cmd2, uint32_t *cmd2_virt)
{
	if (cmd2)
		check_idle(c, AVPU_ENC2);
	c->pCmdEnc1 = cmd1_virt;
	check_idle(c, AVPU_ENC1);
	Rtos_FlushCacheMemory_Jz(cmd1_virt, WHOLE_CACHE);
	FlushCmdListMemory(cmd1_virt);
	FlushCmdListMemory(cmd2_virt);
	assert(cmd1);
	start1(c, cmd1);
	if (cmd2)
		start2(c, cmd2);
}

void AL_EncCore_Encode2(AL_TEncCore *c, AL_PADDR cmd2, uint32_t *cmd2_virt)
{
	c->pCmdEnc2 = cmd2_virt;
	check_idle(c, AVPU_ENC2);
	start2(c, cmd2);
}

void WriteZoneRegisters(AL_TIpCtrl *ip, uint32_t base, const uint32_t *regs, const AVPU_TZone *z)
{
	int i;

	for (i = 0; i < z->uCount; i++)
		ip->vtable->pfnWriteRegister(ip, base + z->uOffset + i * 4, regs[z->uFirst + i]);
}

void AL_EncCore_EncodeJpeg(AL_TEncCore *c, uint32_t *regs)
{
	static const AVPU_TZone zones[] = { { 0x40, 0, 3 }, { 0x58, 6, 16 }, { 0x98, 22, 6 } };
	uint32_t base = AVPU_CORE(c->uNum);
	int i;

	Rtos_FlushCacheMemory_Jz(regs, WHOLE_CACHE);
	Rtos_GetMutex(*c->pMutex);
	reg_write(c, base + AVPU_CORE_RESET, 1);
	for (i = 0; i < 3; i++)
		WriteZoneRegisters(c->pIpCtrl, base, regs, &zones[i]);
	expect1(c);
	call_hooks(c);
	reg_write(c, base + AVPU_CORE_START, UNIT_JPEG);
	Rtos_ReleaseMutex(*c->pMutex);
}
#endif

void AL_EncCore_ReadStatusRegsEnc(AL_TEncCore *c, AL_TEncSliceStatus *sum)
{
	uint32_t *rec = c->pCmdEnc1;
	AL_TEncSliceStatus st;

	for (;; rec += AVPU_CMD_WORDS) {
#if ENC_T41
		InvalidateStatusMemory(rec);
#endif
		EncodingStatusRegsToSliceStatus(rec, &st);
		MergeEncodingStatus(sum, &st);
		/* the original forgets that both are stored minus one */
		sum->uNumLCUs += cmd_get(rec, CMD_SLICE_ROWS) * cmd_get(rec, CMD_SLICE_COLS);
		if (cmd_get(rec, CMD_LAST))
			break;
	}
}

void AL_EncCore_ReadStatusRegsJpeg(AL_TEncCore *c, AL_TEncSliceStatus *st)
{
	uint32_t base = AVPU_CORE(c->uNum) + AVPU_CORE_JPG_STA;

	Rtos_GetMutex(*c->pMutex);
	st->uJpegStatus = reg_read(c, base);
	st->uNumBytes = reg_read(c, base + 4);
	st->bBufOverflow = ENC_T41 ? false : reg_read(c, base + 8) >> 1 & 1;
	Rtos_ReleaseMutex(*c->pMutex);
}

#if !ENC_T41
void AL_EncCore_ResetWPPCore0(AL_TEncCore *c)
{
	if (c->uNum)
		return;
	set_clock(c, 1);
	reg_write(c, AVPU_REG_WPP, 0);
	set_clock(c, 0);
}
#endif

static void irq_unmask(AL_TEncCore *c, int irq)
{
	reg_write(c, AVPU_REG_IRQ_MASK, reg_read(c, AVPU_REG_IRQ_MASK) | 1u << irq);
}

static void irq_mask(AL_TEncCore *c, int irq)
{
	reg_write(c, AVPU_REG_IRQ_MASK, reg_read(c, AVPU_REG_IRQ_MASK) & ~(1u << irq));
}

void AL_EncCore_EnableInterrupts(AL_TEncCore *c, int cores, bool enc2_only, bool enc1, bool enc2)
{
	int i, end = c->uNum + cores;

	if (enc1)
		for (i = c->uNum; i < end; i++)
			irq_unmask(c, AVPU_IRQ_ENC1(i));
	if (!enc2)
		return;
	/* together with the first pass only one core codes in the second */
	if (!enc2_only && enc1)
		end = c->uNum + 1;
	for (i = c->uNum; i < end; i++) {
		if (!ENC_T41 && enc2_only)
			irq_mask(c, AVPU_IRQ_ENC1(i));
		irq_unmask(c, AVPU_IRQ_ENC2(i));
	}
}

void AL_EncCore_EnableEnc2Interrupt(AL_TEncCore *c)
{
	irq_unmask(c, AVPU_IRQ_ENC2(c->uNum));
}

void AL_EncCore_DisableEnc1Interrupt(AL_TEncCore *c)
{
	irq_mask(c, AVPU_IRQ_ENC1(c->uNum));
}

void AL_EncCore_DisableEnc2Interrupt(AL_TEncCore *c)
{
	irq_mask(c, AVPU_IRQ_ENC2(c->uNum));
}

void AL_EncCore_SetJpegInterrupt(AL_TEncCore *c)
{
	irq_unmask(c, AVPU_IRQ_ENC1(c->uNum));
}
