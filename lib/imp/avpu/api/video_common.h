/* SPDX-License-Identifier: MIT */
#ifndef VIDEO_COMMON_H
#define VIDEO_COMMON_H
#include <pthread.h>
#include <semaphore.h>
#include <stddef.h>
#include <stdint.h>

/* the library's interface has 32-bit times, whatever the C library uses */
struct timespec32 { int32_t sec, nsec; };

#ifdef CHIP_T23
uint32_t video_vbm_malloc(int chn, int size, int align);	/* from the encoder channel's memory pool, if it has one */
void video_vbm_free(int chn, uint32_t vaddr);
#else
uint32_t video_vbm_malloc(int size, int align);
void video_vbm_free(uint32_t vaddr);
#endif
uint32_t video_vbm_virt_to_phys(uint32_t);
uint32_t video_vbm_phys_to_virt(uint32_t);
int video_sem_timedwait(sem_t *, const struct timespec32 *relative);

struct video_list { struct video_list *prev, *next; };
struct video_elem { struct video_list list; void *data; size_t size; void (*release)(void *); };
struct video_container {
	struct { pthread_mutex_t lock; struct video_list list; } queue[3];	/* all elements begin in the first */
	struct video_elem *elem;
	int nr;
};
_Static_assert(sizeof(void *) != 4 || (sizeof(struct video_elem) == 0x14 && sizeof(struct video_container) == 0x68), "layout");

void imp_video_push_queue_head(pthread_mutex_t *, struct video_list *queue, struct video_list *elem);
void imp_video_push_queue_tail(pthread_mutex_t *, struct video_list *queue, struct video_list *elem);
void imp_video_pop_queue(pthread_mutex_t *, struct video_list *queue, struct video_list **elem);
struct video_container *imp_video_container_init(unsigned nr, size_t size);
void imp_video_container_deinit(struct video_container *);
#endif
