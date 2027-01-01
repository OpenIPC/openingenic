/* SPDX-License-Identifier: MIT
 * Frame source of T41: channels that get their pictures from the application.  It takes a free frame
 * (DequeueBuffer), fills it and gives it back (QueueBuffer); then it goes the way of a frame of the ISP. */
#include "framesource.h"
#if HAVE_INJECT
#include <stdio.h>
#include <string.h>

/* The functions of this file return -1. */
static struct fs_chn *channel(int chn, const char *func)
{
	if (chn < 0 || chn >= NR_CHANNELS) ERR("%s(): Invalid chnNum %d\n", func, chn);
	else if (!fs) ERR("%s(): FrameSource is invalid,maybe system was not inited yet.\n", func);
	else return &fs->chn[chn];
	return NULL;
}

/* a channel of the ISP has another thread function and other buffers */
static int is_injected(int chn, const char *func)
{
	if (fs_state[chn].inject) return 1;
	ERR("%s(): chan%d is not a channel of IMP_FrameSource_ExternInject_CreateChn()\n", func, chn);
	return 0;
}

static int inject_update(struct group *g, struct vbm_frame *unused)
{
	struct fs_chn *c = &fs->chn[g->id];
	struct fs_state *s = &fs_state[g->id];
	struct vbm_frame *f;
	int r;

	IMP_LOG(2, TAG, "[%s][%s] update\n", g->device->name, g->module->name);
	for (int i = 0; i < NR_OUTPUTS; i++) g->output[i] = NULL;
	s->got = 0;
	if ((r = VBMGetFrame(g->id, &f)) < 0) {
		ERR("VBMGetFrame() error:%d, group->group_index = %d\n", r, g->id);
		return -1;
	}
	if (!s->got) return -1;
	own(f)->fps[0] = fs->fps[0];
	own(f)->fps[1] = fs->fps[1];
	return fs_hand_out(c, s, g, f);
}

int IMP_FrameSource_ExternInject_CreateChn(int chn, IMPFSChnAttr *attr)
{
	const fs_attr *a = (const fs_attr *)attr;
	struct fs_chn *c;
	int r;

	if (get_cpu_id() == -1) return -1;
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return -1; }
	if (!a) { ERR("chnNum=%d, chnAttr is NULL\n", chn); return -1; }
	if (a->a.picWidth & 15) { ERR("chnNum=%d, chnAttr->picWidth should be align to 16\n", chn); return -1; }
	if (!chn && a->a.type != FS_PHY_CHANNEL) {
		ERR("chnNum=%d type=%d must be set to FS_PHY_CHANNEL(%d)\n", chn, a->a.type, FS_PHY_CHANNEL);
		return -1;
	}
	if (!(c = channel(chn, __func__))) return -1;
	pthread_mutex_lock(&fs_api_lock[chn]);
	r = fs_create(chn, c, a, inject_update);
	if (r > 0) fs_state[chn].inject = 1;
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r < 0 ? -1 : 0;
}

int IMP_FrameSource_ExternInject_DestroyChn(int chn)
{
	struct fs_chn *c;
	int r = -1;

	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return -1; }
	if (!(c = channel(chn, __func__))) return -1;
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_ENABLED) ERR("channel num%d is busy, please disable it firstly\n", chn);
	else if (c->state == FS_NONE) r = 0;
	else {
		fs_destroy(chn, c);
		r = 0;
	}
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

int IMP_FrameSource_ExternInject_EnableChn(int chn)
{
	struct fs_chn *c = channel(chn, __func__);
	struct ext *e;
	int r = -1;

	if (!c) return -1;
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_ENABLED) {
		LOGW(TAG, "%s(%d):chn=%d, channel->state is run\n", __func__, __LINE__, chn);
		r = 0;
		goto out;
	}
	if (c->state != FS_CREATED || !is_injected(chn, __func__)) goto out;
	/* The original asks the ISP for the format of a physical channel, without its file. */
	if (c->attr.a.type != FS_EXT_CHANNEL) {
		ERR("%s(): chn %d reset channel attr error\n", __func__, chn);
		goto out;
	}
	if (!(e = ext_alloc(c->attr.a.nrVBs))) { ERR("Failed to fifo_alloc chn:%d\n", chn); goto out; }
	ext_set(&fs_state[chn], e);
	if (fs_open_pool(c) < 0) {
		ext_set(&fs_state[chn], NULL);
		goto out;
	}
	c->state = FS_ENABLED;
	fs_count_state(2, 0);
	r = 0;
out:
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

int IMP_FrameSource_ExternInject_DisableChn(int chn)
{
	struct fs_chn *c = channel(chn, __func__);
	int r = -1;

	if (!c) return -1;
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state != FS_ENABLED) ERR("%s(): chan%d isn't running\n", __func__, chn);
	else if (is_injected(chn, __func__)) {
		c->state = FS_CREATED;
		fs_flush(c, __func__, __LINE__);
		ext_set(&fs_state[chn], NULL);
		fs_close_pool(chn);
		fs_count_state(-2, 0);
		r = 0;
	}
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

/* does not wait */
int IMP_FrameSource_DequeueBuffer(int chn, IMPFrameInfo **frame)
{
	struct vbm_frame *f;
	int n;

	if (!channel(chn, __func__) || !frame) return -1;
	if ((n = ext_take_free(&fs_state[chn])) < 0) {
		ERR("fifo get free frame err:%s(%d),chnNum=%d.\n", __func__, __LINE__, chn);
		return -1;
	}
	if (!(f = VBMGetFrameInstance(chn, n))) {
		ERR("VBMGetFrameInstance frame err:%s(%d),chnNum=%d.\n", __func__, __LINE__, chn);
		return -1;
	}
	*frame = (IMPFrameInfo *)f;
	return 0;
}

int IMP_FrameSource_QueueBuffer(int chn, IMPFrameInfo *frame)
{
	struct fs_chn *c = channel(chn, __func__);
	struct module *m = NULL;
	int r = -1;

	if (!c || !frame) return -1;
	/* else the channel and its thread could go away meanwhile */
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_ENABLED && ext_put_ready(&fs_state[chn], frame->index) == 0) m = c->group->module;
	else ERR("fifo put use frame err:%s(%d),chnNum=%d.\n", __func__, __LINE__, chn);
	if (m) r = m->put(m, &fs_tick);
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}
#endif
