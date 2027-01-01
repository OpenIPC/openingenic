/* SPDX-License-Identifier: GPL-2.0 */
/*
 * (C) COPYRIGHT 2011 - 2015 Apical Limited
 */

#ifndef SYSTEM_CHARDEV_H
#define SYSTEM_CHARDEV_H

int system_chardev_init(void);
int system_chardev_read(char *data, int size);
int system_chardev_write(const char *data, int size);
int system_chardev_destroy(void);

#endif /* SYSTEM_CHARDEV_H */
