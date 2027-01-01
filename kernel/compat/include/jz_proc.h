/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __JZ_PROC_H__
#define __JZ_PROC_H__

#include <linux/namei.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

/*
 * /proc/jz belongs to the vendor kernel. Here the first module that needs it makes it, and it stays. A path that has
 * the directory in it finds the entry, so nobody has to keep the pointer.
 */
static inline struct proc_dir_entry *jz_proc_mkdir(char *s)
{
	char name[64];
	struct path path;

	if (kern_path("/proc/jz", LOOKUP_FOLLOW, &path) == 0)
		path_put(&path);
	else
		proc_mkdir("jz", NULL);

	snprintf(name, sizeof(name), "jz/%s", s);
	return proc_mkdir(name, NULL);
}

#endif
