// SPDX-License-Identifier: MIT
/*
 * T41: the names of the last calls, for finding out what an application does.
 * IMPISP_API_setMaxNum() switches it on, IMPISP_API_Save() writes a line for
 * each, the oldest first. The original also keeps times and arguments, which
 * nothing can read.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "isp4.h"

#ifdef CHIP_T41

#define TRACE_MIN	501
#define NAME_SIZE	64

/* the original changes its list without a lock */
static pthread_mutex_t trace_mutex = PTHREAD_MUTEX_INITIALIZER;
unsigned int isp_trace_max;

struct trace_entry {
	struct trace_entry *next;
	char name[NAME_SIZE];
};

static struct trace_entry *oldest, *newest;
static unsigned int entries;

void isp_trace_add(const char *func)
{
	struct trace_entry *e;

	pthread_mutex_lock(&trace_mutex);
	if (entries < isp_trace_max) {
		e = malloc(sizeof(*e));
		if (!e)
			goto out;
		entries++;
	} else {
		e = oldest;
		if (!e)
			goto out;
		oldest = e->next;
		if (!oldest)
			newest = NULL;
	}
	snprintf(e->name, sizeof(e->name), "%s", func);
	e->next = NULL;
	if (newest)
		newest->next = e;
	else
		oldest = e;
	newest = e;
out:
	pthread_mutex_unlock(&trace_mutex);
}

int IMPISP_API_setMaxNum(unsigned int num)
{
	ISP_TRACE_FUNC(__func__);
	pthread_mutex_lock(&trace_mutex);
	if (num >= TRACE_MIN)
		isp_trace_max = num;
	pthread_mutex_unlock(&trace_mutex);
	return 0;
}

int IMPISP_API_Save(const char *path)
{
	FILE *f;

	if (!entries)
		return 0;
	f = fopen(path, "w+");
	if (!f)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: Unable to open %s!\n", path);
	pthread_mutex_lock(&trace_mutex);
	for (const struct trace_entry *e = oldest; e; e = e->next) {
		fputs(e->name, f);
		fputc('\n', f);
	}
	pthread_mutex_unlock(&trace_mutex);
	fclose(f);
	return 0;
}
#endif
