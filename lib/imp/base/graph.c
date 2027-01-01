/* SPDX-License-Identifier: MIT */
/*
 * Devices, groups, modules: the graph that carries frames from the source to the encoder.
 *
 * A module is a thread with a queue.  It takes a frame, lets its group work on it and puts the
 * group's outputs into the queues of the modules bound to it.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>
#include "base.h"

static struct module *modules[NR_DEVICES][NR_GROUPS];
/* protects the table and every module's list of observers; never held while a queue is waited for */
static pthread_mutex_t graph_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * The life of a module.  This stands before the module in its memory: other parts know the layout of
 * the module itself.  Who uses somebody else's module without graph_lock holds a reference, and
 * FreeModule() waits for the last one.  It wakes those that wait for a place in the queue, so that
 * this does not last; nobody may wait for anything else with a reference.
 */
struct life {
	int refs;	/* graph_lock */
	int dying;	/* set with graph_lock and the module's lock, read with one of them or atomically */
} __attribute__((aligned(16)));
static pthread_cond_t unused = PTHREAD_COND_INITIALIZER;

static struct life *life(struct module *m) { return (struct life *)m - 1; }

static int is_dying(struct module *m) { return __atomic_load_n(&life(m)->dying, __ATOMIC_ACQUIRE); }

/*
 * A walk over the observers a module has now.  Only the one it is at has a reference: the walk may
 * be held up there, and the others can go meanwhile; FreeModule() takes them out.
 */
struct walk {
	struct walk *next;
	int n, cancel;
	struct module *to[NR_OBSERVERS];
	struct vbm_frame **frame[NR_OBSERVERS];
	char drops[NR_OBSERVERS];
};
static struct walk *walks;

/* ------------------------------ device ------------------------------ */
struct device *alloc_device(const char *name, int priv_size)
{
	struct device *d = calloc(1, sizeof *d + priv_size);
	int len = strlen(name);

	if (!d) {
		LOGE("Device", "malloc device error\n");
		return NULL;
	}
	if (len >= (int)sizeof d->name) {	/* the original forgets the final 0 */
		LOGE("Device", "The length of name %d is longer that %d\n", len, (int)sizeof d->name);
		free(d);
		return NULL;
	}
	strcpy(d->name, name);
	return d;
}

void free_device(struct device *d)
{
	if (!d) {
		LOGE("Device", "device is NULL\n");
		return;
	}
	for (int i = 0; i < d->nr_groups && i < NR_GROUPS; i++)
		if (d->group[i]) {
			destroy_group(d->group[i], d->id);
			d->group[i] = NULL;
		}
	free(d);
}

/* ------------------------------ group ------------------------------ */
/* Frames of the frame source and of the FB belong to their own pools; every other block drops the
 * reference it got with the frame when it failed or nobody follows it. */
static int drops_frames(const struct device *d)
{
	return d && d->id != DEV_ID_FS && d->id != 6 /* FB */;
}

static int group_process(struct group *g, struct vbm_frame *f)
{
	int r;

#if defined CHIP_T31 || defined CHIP_T40
	prctl(PR_SET_NAME, "group_update");
#endif
	r = g->update(g, f);
	if ((r < 0 || !g->module->nr_observers) && drops_frames(g->device) && VBMReleaseFrame(f) < 0)
		LOGE("Group", "%s(%d)VBMReleaseFrame failed, group->module->name = %s, frame->pool_idx=%d, frame->index=%d\n",
		     __func__, __LINE__, g->module->name, f->pool, f->index);
	return r;
}

struct group *create_group(int dev, int grp, const char *name, int (*update)(struct group *, struct vbm_frame *))
{
	struct module *m;

	if (dev < 0 || dev >= NR_DEVICES || grp < 0 || grp >= NR_GROUPS) return NULL;
	m = AllocModule(name, sizeof(struct group));
	if (!m) return NULL;	/* the original writes through NULL here */
	m->group->update = update;
	m->group->id = grp;
	m->group->module = m;
	m->process = group_process;
	pthread_mutex_lock(&graph_lock);
	modules[dev][grp] = m;
	pthread_mutex_unlock(&graph_lock);
	return m->group;
}

int destroy_group(struct group *g, int dev)
{
	(void)dev;
	FreeModule(g->module);	/* also takes it out of the table */
	return 0;
}

/* graph_lock is held; the numbers come from the application */
static struct module *at(int dev, int grp)
{
	if (dev < 0 || dev >= NR_DEVICES || grp < 0 || grp >= NR_GROUPS) return NULL;
	return modules[dev][grp];
}

struct module *get_module(int dev, int grp)
{
	struct module *m;

	pthread_mutex_lock(&graph_lock);
	m = at(dev, grp);
	pthread_mutex_unlock(&graph_lock);
	return m;
}

/* the same with a reference, for module_unref() */
struct module *module_ref(int dev, int grp)
{
	struct module *m;

	pthread_mutex_lock(&graph_lock);
	m = at(dev, grp);
	if (m) life(m)->refs++;
	pthread_mutex_unlock(&graph_lock);
	return m;
}

void module_unref(struct module *m)
{
	if (!m) return;
	pthread_mutex_lock(&graph_lock);
	if (!--life(m)->refs && is_dying(m)) pthread_cond_broadcast(&unused);
	pthread_mutex_unlock(&graph_lock);
}

/* graph_lock is held */
static int find(struct module *m, int *dev, int *grp)
{
	for (int i = 0; i < NR_DEVICES * NR_GROUPS; i++)
		if (modules[i / NR_GROUPS][i % NR_GROUPS] == m) {
			if (dev) *dev = i / NR_GROUPS;
			if (grp) *grp = i % NR_GROUPS;
			return 0;
		}
	return -1;
}

int get_module_location(struct module *m, int *dev, int *grp)
{
	int r;

	pthread_mutex_lock(&graph_lock);
	r = find(m, dev, grp);
	pthread_mutex_unlock(&graph_lock);
	return r;
}

/* Where o gets its frames from, and its place among the observers there.  1: from nowhere. */
int get_module_subject(struct module *o, int *dev, int *grp, int *place)
{
	struct module *s;
	int i, r = 1;

	pthread_mutex_lock(&graph_lock);
	s = o->subject;
	if (s) {
		for (i = 0; i < s->nr_observers && s->observer[i].module != o; i++) ;
		*place = i < s->nr_observers ? i : -1;
		r = find(s, dev, grp);
	}
	pthread_mutex_unlock(&graph_lock);
	return r;
}

/* ------------------------------ module ------------------------------ */
/* The slots 0 .. nr_observers-1 are in use, without holes: the original leaves some when the first
 * of two observers goes, and then neither feeds the other one nor survives a flush. */
static int add_observer(struct module *m, struct module *o, struct vbm_frame **frame)
{
	int i, r = -1;

	pthread_mutex_lock(&graph_lock);
	i = m->nr_observers;
	if (i < NR_OBSERVERS && !is_dying(m) && !is_dying(o)) {
		m->observer[i].module = o;
		m->observer[i].frame = frame;
		m->nr_observers++;
		o->subject = m;
		r = 0;
	}
	pthread_mutex_unlock(&graph_lock);
	if (r) printf("%s %s error: Can't add more observers\n", m->name, __func__);
	return r;
}

/* graph_lock is held */
static int detach(struct module *m, struct module *o)
{
	for (int i = 0; i < m->nr_observers; i++)
		if (m->observer[i].module == o) {
			int last = --m->nr_observers;

			memmove(&m->observer[i], &m->observer[i + 1], (last - i) * sizeof m->observer[0]);
			memset(&m->observer[last], 0, sizeof m->observer[0]);
			if (o->subject == m) o->subject = NULL;
			return 0;
		}
	return -1;
}

static int remove_observer(struct module *m, struct module *o)
{
	int r;

	pthread_mutex_lock(&graph_lock);
	r = detach(m, o);
	pthread_mutex_unlock(&graph_lock);
	if (r) printf("%s %s error: Can't find observer: %s\n", m->name, __func__, o->name);
	return r;
}

static void walk_begin(struct walk *w, struct module *m)
{
	/* the walk is on the stack: the thread must not go in the middle of it */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &w->cancel);
	pthread_mutex_lock(&graph_lock);
	w->n = m->nr_observers;
	for (int i = 0; i < w->n; i++) {
		w->to[i] = m->observer[i].module;
		w->frame[i] = m->observer[i].frame;
		w->drops[i] = drops_frames(w->to[i]->group->device);
	}
	w->next = walks;
	walks = w;
	pthread_mutex_unlock(&graph_lock);
}

/* with a reference; NULL if it is gone */
static struct module *walk_to(struct walk *w, int i)
{
	struct module *m;

	pthread_mutex_lock(&graph_lock);
	m = w->to[i];
	if (m) life(m)->refs++;
	pthread_mutex_unlock(&graph_lock);
	return m;
}

static void walk_end(struct walk *w)
{
	struct walk **p = &walks;

	pthread_mutex_lock(&graph_lock);
	while (*p != w) p = &(*p)->next;
	*p = w->next;
	pthread_mutex_unlock(&graph_lock);
	pthread_setcancelstate(w->cancel, NULL);
}

/* Waits while the queue is full.  A module that is being freed takes no frame any more. */
static int put(struct module *m, struct vbm_frame **frame)
{
	struct vbm_frame *f = *frame;
	int dying;

	if (!f) return 0;
#ifdef CHIP_T41
	/* no waiting here: the frame is passed over; the original does not give its reference back */
	if (m->count >= 8) {
		if (drops_frames(m->group->device)) vbm_drop_frame(f);
		return 0;
	}
#endif
	sem_wait(&m->empty);
	pthread_mutex_lock(&m->lock);
	dying = is_dying(m);
	if (!dying) {
		m->wp->frame = f;
		m->wp = m->wp->next;
		m->count++;
	}
	pthread_mutex_unlock(&m->lock);
	if (dying) {
		sem_post(&m->empty);	/* for the next one that waits */
		if (drops_frames(m->group->device)) vbm_drop_frame(f);
		return 0;
	}
	sem_post(&m->full);
	return 0;
}

static int notify_observers(struct module *m)
{
	struct walk w;

	/* put() may wait, and somebody may unbind or free an observer meanwhile */
	walk_begin(&w, m);
	for (int i = 0; i < w.n; i++) {
		struct vbm_frame *f = w.frame[i] ? *w.frame[i] : NULL;
		struct module *o;

		if (!f) continue;
		o = walk_to(&w, i);
		if (!o) {
			if (w.drops[i]) vbm_drop_frame(f);
			continue;
		}
		if (o->put(o, w.frame[i]) < 0) {
			vbm_drop_frame(f);
			LOGE("Module", "%s update failed, frame->pool_idx=%d, frame->index = %d\n", o->name, f->pool, f->index);
		}
		module_unref(o);
	}
	walk_end(&w);
	return 0;
}

static struct vbm_frame *read_msg(struct module *m)
{
	struct vbm_frame *f;

	pthread_mutex_lock(&m->lock);
	if (!m->count) {
		pthread_mutex_unlock(&m->lock);
		LOGW("Module", "read msg error: Empty\n");
		return NULL;
	}
	f = m->rp->frame;
	m->rp = m->rp->next;
	m->count--;
	pthread_mutex_unlock(&m->lock);
	sem_post(&m->empty);
	return f;
}

static void *module_thread(void *arg)
{
	struct module *m = arg;

	prctl(PR_SET_NAME, m->name);
	for (;;) {
		struct vbm_frame *f;

		m->busy = 0;
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		sem_wait(&m->full);
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		m->busy = 1;
		f = read_msg(m);
		if (!f || !m->process) continue;
		if (m->process(m->group, f) >= 0) m->notify_observers(m);
#if MODULE_DONE
		if (m->done) m->done(m->group, f);
#endif
		m->processed++;
	}
	return NULL;
}

struct module *AllocModule(const char *name, int extra)
{
	int len = strlen(name), e;
	struct module *m;
	struct life *l;

	if (len > (int)sizeof m->name) {
		printf("The length of name %d is longer that %d\n", len, (int)sizeof m->name);
		return NULL;
	}
	l = calloc(1, sizeof *l + sizeof *m + extra);
	if (!l) {
		puts("malloc module error");
		return NULL;
	}
	m = (struct module *)(l + 1);
	/* a name of 16 characters is allowed, but needs its final 0 */
	memcpy(m->name, name, len < (int)sizeof m->name ? len : (int)sizeof m->name - 1);
	sem_init(&m->full, 0, 0);
	sem_init(&m->empty, 0, QUEUE_LEN);
	pthread_mutex_init(&m->lock, NULL);
	m->add_observer = add_observer;
	m->remove_observer = remove_observer;
	m->notify_observers = notify_observers;
	m->put = put;
	for (int i = 0; i < QUEUE_LEN; i++) m->queue[i].next = &m->queue[(i + 1) % QUEUE_LEN];
	m->wp = m->rp = m->queue;
	/* last: the original starts the thread before the queue exists */
	e = pthread_create(&m->thread, NULL, module_thread, m);
	if (e) {
		printf("module_thread module->name=%s create error:%s\n", m->name, strerror(e));
		pthread_mutex_destroy(&m->lock);
		sem_destroy(&m->empty);
		sem_destroy(&m->full);
		free(l);
		return NULL;
	}
	return m;
}

/* From here on nobody finds the module.  The caller may forget to unbind; the original leaves pointers
 * to the freed module then. */
static void leave_graph(struct module *m)
{
	pthread_mutex_lock(&graph_lock);
	pthread_mutex_lock(&m->lock);
	__atomic_store_n(&life(m)->dying, 1, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&m->lock);
	for (struct walk *w = walks; w; w = w->next)
		for (int i = 0; i < w->n; i++) if (w->to[i] == m) w->to[i] = NULL;
	for (int i = 0; i < NR_DEVICES * NR_GROUPS; i++) {
		struct module **s = &modules[i / NR_GROUPS][i % NR_GROUPS];

		if (*s == m) *s = NULL;
		while (*s && !detach(*s, m)) ;
	}
	while (m->nr_observers) detach(m, m->observer[0].module);
	pthread_mutex_unlock(&graph_lock);
}

void FreeModule(struct module *m)
{
	int e;

	leave_graph(m);
	sem_post(&m->empty);	/* see put() */
	e = pthread_cancel(m->thread);
	if (e) printf("%s: pthread_cancel error: %s\n", __func__, strerror(e));
	pthread_join(m->thread, NULL);
	pthread_mutex_lock(&graph_lock);
	while (life(m)->refs) pthread_cond_wait(&unused, &graph_lock);
	pthread_mutex_unlock(&graph_lock);
	pthread_mutex_destroy(&m->lock);
	sem_destroy(&m->full);
	sem_destroy(&m->empty);
	/* frames nobody will process; the original frees only every other one */
	if (drops_frames(m->group->device))
		for (; m->count > 0; m->count--, m->rp = m->rp->next) vbm_drop_frame(m->rp->frame);
	free(life(m));
}

void BindObserverToSubject(struct module *src, struct module *dst, struct vbm_frame **output)
{
	if (!src) puts("module_src is NULL!");
	else if (!dst) puts("module_dst is NULL!");
	else src->add_observer(src, dst, output);
}

void UnBindObserverFromSubject(struct module *src, struct module *dst)
{
	if (!src) puts("module_src is NULL!");
	else if (!dst) puts("module_dst is NULL!");
	else src->remove_observer(src, dst);
}

/* frames in the queue; a producer may have taken a place already and not filled it yet */
static int pending(struct module *m)
{
	int empty, full;

	sem_getvalue(&m->empty, &empty);
	sem_getvalue(&m->full, &full);
	return QUEUE_LEN - empty > full ? QUEUE_LEN - empty : full;
}

/* ref: m comes with a reference, which is given back before the wait for the next ones */
static int flush_tree(struct module *m, int ref)
{
	char name[sizeof m->name + 1] = "";
	struct walk w;
	int r = 0;

	for (int i = 0; (pending(m) || m->busy) && !is_dying(m); i++) {
		if (i == 255) {
#if defined CHIP_T31 || defined CHIP_T40 || defined CHIP_T41
			LOGE("Module", "flush module:%s timeout, nr_module_empty_msg=%d in_process=%d\n",
			     m->name, pending(m), m->busy);
			if (ref) module_unref(m);
			return -1;
#else
			break;
#endif
		}
		usleep(20000);
	}
	memcpy(name, m->name, sizeof m->name);
	walk_begin(&w, m);
	if (ref) module_unref(m);
	for (int i = 0; i < w.n && !r; i++) {
		struct module *o = walk_to(&w, i);

		if (o && flush_tree(o, 1) < 0) {
			LOGE("Module", "flush module:%s observer-%d error\n", name, i);
			r = -1;
		}
	}
	walk_end(&w);
	return r;
}

/* Wait until the module and all that follow it have no frame left.  On T10 to T30 a module that takes too long is passed over. */
int flush_module_tree_sync(struct module *m)
{
	return flush_tree(m, 0);
}
