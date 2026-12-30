#include <linux/debugfs.h>
#include <linux/module.h>
#include <tx-isp-debug.h>
#include <tx-isp-common.h>
#include <tx-isp-device.h>

/* -------------------debugfs interface------------------- */
static int print_level = ISP_WARNING_LEVEL;
module_param(print_level, int, S_IRUGO);
MODULE_PARM_DESC(print_level, "isp print level");

static int isp_clk = 100000000;
module_param(isp_clk, int, S_IRUGO);
MODULE_PARM_DESC(isp_clk, "isp core clock");

int isp_printf(unsigned int level, unsigned char *fmt, ...)
{
	struct va_format vaf;
	va_list args;
	int r = 0;

	if(level >= print_level){
		va_start(args, fmt);

		vaf.fmt = fmt;
		vaf.va = &args;

		r = printk("%pV",&vaf);
		va_end(args);
		if(level >= ISP_ERROR_LEVEL)
			dump_stack();
	}
	return r;
}

int get_isp_clk(void)
{
	return isp_clk;
}

/*
 * One process at a time in the nodes' and /proc functions that use what a stop
 * frees: the firmware's buffers and parameters, the sensor and its attributes.
 * Only the entries take it, before any other mutex, never what they call; those
 * that wait for a frame do without.
 */
static DEFINE_MUTEX(entry_mlock);

void tx_isp_entry_lock(void)
{
	private_mutex_lock(&entry_mlock);
}

void tx_isp_entry_unlock(void)
{
	private_mutex_unlock(&entry_mlock);
}
