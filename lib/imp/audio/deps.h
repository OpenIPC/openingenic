/* SPDX-License-Identifier: MIT */
/* Everything the audio part needs from the rest of libimp. */
#ifndef DEPS_H
#define DEPS_H

#include <stdint.h>
#include <stdio.h>

int64_t IMP_System_GetTimeStamp(void);
/* Kernel time of the start of IMP_System's clock, in us (T23, T41). */
extern int64_t timestamp_base;
int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int target, const char *tag,
	const char *file, int line, const char *func, const char *fmt, ...);

/* The debug shell of libimp (impdbg): named hooks in a shared page. */
int func_init(void);
int dsys_func_share_mem_register(int group, int index, const char *name,
	int (*fn)(void *));

enum { LOG_INFO = 4, LOG_WARN = 5, LOG_ERR = 6 };

/* Each source file defines TAG before it logs. */
#define LOG(level, ...) \
	imp_log_fun(level, IMP_Log_Get_Option(), 2, TAG, __FILE__, __LINE__, \
		__func__, __VA_ARGS__)
#define INFO(...) LOG(LOG_INFO, __VA_ARGS__)
#define WARN(...) LOG(LOG_WARN, __VA_ARGS__)
#define ERR(...)  LOG(LOG_ERR, __VA_ARGS__)

/* The second log form: function and line are part of the text. */
#define ERRLN(fmt, ...) \
	ERR("[%s] [%d] " fmt, __func__, __LINE__, ##__VA_ARGS__)

#endif
