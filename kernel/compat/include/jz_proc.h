/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __JZ_PROC_H__
#define __JZ_PROC_H__

#ifdef CONFIG_INGENIC_CAMERA
#include <linux/ingenic-camera.h>
#endif
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#ifndef CONFIG_INGENIC_CAMERA
/* compat.h makes /proc/jz, if it is not there */
static inline struct proc_dir_entry *jz_proc_mkdir(char *s)
{
	char name[64];

	snprintf(name, sizeof(name), "jz/%s", s);
	return proc_mkdir(name, NULL);
}
#endif

#endif
