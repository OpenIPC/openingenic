/* SPDX-License-Identifier: MIT */
/*
 * A fixed set of equal buffers that travel between a free and a full queue.
 * No locking: the owner of the audio_buf holds its own lock around each call.
 */
#ifndef ABUF_H
#define ABUF_H

struct audio_buf;
struct audio_node;

enum abuf_queue { ABUF_FREE, ABUF_FULL };

struct audio_buf *audio_buf_alloc(int num, int size, int infosize);
void audio_buf_free(struct audio_buf *ab);
/* Take the oldest node out of a queue; NULL when the queue is empty. */
struct audio_node *audio_buf_get_node(struct audio_buf *ab, enum abuf_queue q);
/* Look at the oldest node and leave it in the queue. */
struct audio_node *audio_buf_try_get_node(struct audio_buf *ab, enum abuf_queue q);
void audio_buf_put_node(struct audio_buf *ab, struct audio_node *n, enum abuf_queue q);
/* Free the node with this data; -1 if there is none or it is in a queue already. */
int audio_buf_give_back(struct audio_buf *ab, const void *data);
/* Move all full nodes back to the free queue. */
void audio_buf_clear(struct audio_buf *ab);
int audio_buf_get_num(struct audio_buf *ab, enum abuf_queue q);

void *audio_buf_node_get_info(struct audio_node *n);
void *audio_buf_node_get_data(struct audio_node *n);
int audio_buf_node_index(struct audio_node *n);

#endif
