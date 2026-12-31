/* SPDX-License-Identifier: MIT
 * Pictures that the ISP draws while it writes the frame, for the chips that can (see NEW_API).
 *
 * Each channel has eight regions.  T41 has memory for one channel only, the original writes behind it for
 * the second; here that is an error.  The pictures lie in a pool of their own; the ISP gets
 * physical addresses, so all of them are told anew after the pool moved something. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "osd_int.h"
#if NEW_API

#define TAG "ISPOSD"
#ifdef CHIP_T41
enum { NR_CHN = 1, NR_PIC = 8 };
#else
enum { NR_CHN = 2, NR_PIC = 8 };
#endif

int fsgetframeparam(int chn, IMPFrameInfo *);
#ifdef CHIP_T23
#define FRAME_CHN(chn) ((chn) ? 3 : 0)	/* the first channel of the sensor */
#else
#define FRAME_CHN(chn) (chn)
#endif
int IMP_OSD_UpdateRgnAttrData_ISP(int chn, int handle, IMPIspOsdAttrAsm *);

struct isp_region {
	int handle;
	int created;
	struct isp_region *next;
	IMPIspOsdAttrAsm attr;		/* pic.osd_image: in the pool, virtual */
};

static struct isp_osd {
	pthread_mutex_t lock;
	struct {
		struct isp_region *free, *used;		/* in the order they are taken and told */
		struct isp_region rgn[NR_PIC];
	} chn[NR_CHN];
	struct osd_mem mem;
	struct imp_alloc pool;
} *gisp;
static int pool_size = ISP_POOL_SIZE;

int IMP_OSD_SetPoolSize_ISP(int size)
{
	if (size <= 0) {
		LOGE(TAG, "[%s][%d]IMP_OSD_SetPoolSize_ISP failed,size:%d!\n", __func__, __LINE__, size);
		return -1;
	}
	LOGE(TAG, "[%s][%d]\tIMP_OSD_SetPoolSize_ISP,size:%d\n", __func__, __LINE__, size);	/* no error, but the original's level */
	pool_size = size;	/* for the next IMP_OSD_Init_ISP() */
	return 0;
}

int isp_osd_init(void)
{
	struct isp_osd *o;
	int c, i;

	if (gisp)		/* the original loses the old one */
		return 0;
	o = calloc(1, sizeof *o);
	if (!o || IMP_Alloc(&o->pool, pool_size, "IspOsdMem") < 0) {
		LOGE(TAG, "[%s][%d]IMP_Alloc(%d) failed\n", "alloc_IspOsd", __LINE__, pool_size);
		LOGE(TAG, "alloc_IspOsd failed!\n");
		free(o);
		return -1;
	}
	osd_mem_init(&o->mem, o->pool.vaddr, pool_size);
	pthread_mutex_init(&o->lock, NULL);
	for (c = 0; c < NR_CHN; c++) {
		for (i = 0; i < NR_PIC; i++) {
			o->chn[c].rgn[i].handle = i;
			o->chn[c].rgn[i].next = i + 1 < NR_PIC ? &o->chn[c].rgn[i + 1] : NULL;
		}
		o->chn[c].free = o->chn[c].rgn;
	}
	gisp = o;
	return 0;
}
int IMP_OSD_Init_ISP(void) { return isp_osd_init(); }

void isp_osd_exit(void)
{
	struct isp_osd *o = gisp;

	if (!o) {
		LOGE(TAG, "[%s][%d], pIsposd is null,resource has been destroyed\n", "IMP_OSD_Exit_ISP", __LINE__);
		return;
	}
	gisp = NULL;
	osd_mem_exit(&o->mem);
	IMP_Free(&o->pool, o->pool.vaddr);
	pthread_mutex_destroy(&o->lock);
	free(o);
}
void IMP_OSD_Exit_ISP(void) { isp_osd_exit(); }

/* ------------------------------ helpers ------------------------------ */
static int bad_place(int chn, int handle, const char *func)
{
	if ((unsigned)chn >= NR_CHN) {
		LOGE(TAG, "[%s][%d]\tchn%d is invalid\n", func, __LINE__, chn);
		return 1;
	}
	if ((unsigned)handle >= NR_PIC) {
		LOGE(TAG, "[%s][%d] ISPOSD Invalidate handle(%d)\n", func, __LINE__, handle);
		return 1;
	}
	return 0;
}
#define BAD_PLACE(chn, handle) bad_place(chn, handle, __func__)

static int not_ready(const char *func)
{
	if (gisp)
		return 0;
	LOGE(TAG, "[%s][%d], pIsposd is null,resource has been destroyed\n", func, __LINE__);
	return 1;
}

static void append(struct isp_region **list, struct isp_region *r)
{
	while (*list)
		list = &(*list)->next;
	*list = r;
	r->next = NULL;
}

static void remove_from(struct isp_region **list, struct isp_region *r)
{
	while (*list != r)
		list = &(*list)->next;
	*list = r->next;
}

static int picture_size(const isp_osd_pic *p, const char *func)
{
	if (p->osd_stride && p->osd_height)
		return p->osd_stride * p->osd_height;
	LOGE(TAG, "[%s][%d] stride(%d) height(%d) is invalid,check!\n", "IspOsd_rgnsize", __LINE__, p->osd_stride, p->osd_height);
	LOGE(TAG, "%s,%d:malloc pData size=%d failed\n", func, __LINE__, -1);
	return -1;
}

#if defined CHIP_T23
/* The format of the pictures; there is one for all of them.  -1: the ISP refused. */
static int tell_format(int chn, const struct isp_region *r)
{
	IMPISPOSDAttr f = r->attr.stsinglepicAttr.chnOSDAttr;
	int sensor = r->attr.stsinglepicAttr.sensornum, ret = 0;

	if (sensor == 0)
		ret = IMP_ISP_Tuning_SetOSDAttr(&f);
	else if (sensor == 1)
		ret = IMP_ISP_Tuning_SetOSDAttr_Sec(&f);
	else
		LOGE(TAG, "Sensornum Error!!! Current Sensornum is %d\n", sensor);
	if (ret >= 0)
		return 0;
	LOGE(TAG, "[%s][%d]\tIMP_ISP_Tuning_SetOSDAttr err!!!\n", "OsdnotifyIsp", __LINE__);
	return -1;
}

static int tell_block(int chn, const struct isp_region *r, isp_osd_pic *pic)
{
	switch (r->attr.stsinglepicAttr.sensornum) {
	case 0: return IMP_ISP_Tuning_SetOSDBlock(pic);
	case 1: return IMP_ISP_Tuning_SetOSDBlock_Sec(pic);
	default: return 0;
	}
}
#elif defined CHIP_T41
static int tell_format(int chn, const struct isp_region *r)
{
	IMPISPOSDAttr f = r->attr.stsinglepicAttr.chnOSDAttr;

	if (IMP_ISP_Tuning_SetOSDAttr(chn, &f) >= 0)
		return 0;
	LOGE(TAG, "[%s][%d]\tIMP_ISP_Tuning_SetOSDAttr err!!!\n", "OsdnotifyIsp", __LINE__);
	return -1;
}

static int tell_block(int chn, const struct isp_region *r, isp_osd_pic *pic) { return IMP_ISP_Tuning_SetOSDBlock(chn, pic); }
#endif

static uint32_t image_paddr(const struct isp_osd *o, const struct isp_region *r)
{
	uint32_t paddr = (uint32_t)(uintptr_t)r->attr.stsinglepicAttr.pic.osd_image - o->pool.vaddr + o->pool.paddr;

	if (paddr & 7)
		printf("[%s][%d]##################pData:%#x is not 8 align,handl%d####################\n", "OsdnotifyIsp", __LINE__, paddr, r->handle);
	return paddr;
}

/* -1: the ISP refused */
static int tell_region(const struct isp_osd *o, int chn, const struct isp_region *r)
{
	isp_osd_single a = r->attr.stsinglepicAttr;

	a.pic.osd_image = (char *)(uintptr_t)image_paddr(o, r);
#ifdef CHIP_T40
	if (IMP_ISP_SetSingleOSDAttr(0, &a) >= 0)	/* the first sensor; a.chx is the channel */
		return 0;
	LOGE(TAG, "[%s][%d]\tIMP_ISP_SetSingleOSDAttr err!!!\n", "OsdnotifyIsp", __LINE__);
#else
	if (tell_format(chn, r) < 0)
		return -1;
	if (tell_block(chn, r, &a.pic) >= 0)
		return 0;
	LOGE(TAG, "[%s][%d]\tIMP_ISP_Tuning_SetOSDBlock err!!!\n", "OsdnotifyIsp", __LINE__);
#endif
	return -1;
}

/* tell the ISP all regions of a channel that got attributes */
static void tell_isp(struct isp_osd *o, int chn)
{
	struct isp_region *r;

	for (r = o->chn[chn].used; r; r = r->next) {
		const isp_osd_pic *pic = &r->attr.stsinglepicAttr.pic;

#ifdef CHIP_T40
		/* the original hides picture 0 for a region without attributes */
		if (!pic->osd_image)
			continue;
#else
		if (pic->pinum != r->handle)		/* no attributes yet */
			continue;
		if (!pic->osd_image && pic->osd_enable)	/* region 0: the original lets the ISP read what is there */
			continue;
#endif
		if (tell_region(o, chn, r) < 0)
			return;
	}
}

/* after osd_mem_alloc(): tell regions and ISP where the pictures are now */
static void follow_moves(struct isp_osd *o)
{
	struct osd_mem_node *n;
	struct isp_region *r;
	int c, moved = 0;

	/* Ascending, and pictures only move down: no new address equals an old one still to come. */
	for (n = o->mem.first; n; n = n->next) {
		if (n->addr == n->old)
			continue;
		moved = 1;
		for (c = 0; c < NR_CHN; c++)
			for (r = o->chn[c].used; r; r = r->next)
				if (r->attr.stsinglepicAttr.pic.osd_image == (char *)(uintptr_t)n->old) {
					r->attr.stsinglepicAttr.pic.osd_image = (char *)(uintptr_t)n->addr;
					goto next;
				}
next:
		n->old = n->addr;
	}
	/* T40 tells all of them after every IMP_OSD_SetRgnAttr_PicISP() */
#ifdef CHIP_T40
	moved = 1;
#endif
	if (moved)
		for (c = 0; c < NR_CHN; c++)
			tell_isp(o, c);
}

/* ------------------------------ regions ------------------------------ */
int IMP_OSD_CreateRgn_ISP(int chn, IMPIspOsdAttrAsm *a)
{
	struct isp_region *r;

	if (BAD_PLACE(chn, 0))
		return -1;
	if (a) {
		LOGE(TAG, "[%s][%d]pIspOsdAttr is not null,not support yet.\n", __func__, __LINE__);
		return -1;
	}
	if (not_ready(__func__))
		return -1;
	pthread_mutex_lock(&gisp->lock);
	r = gisp->chn[chn].free;
	if (r) {
		remove_from(&gisp->chn[chn].free, r);
		append(&gisp->chn[chn].used, r);
		r->created = 1;
	}
	pthread_mutex_unlock(&gisp->lock);
	if (r)
		return r->handle;
	LOGE(TAG, "pIsposd->IspOsdChn[chn].freerlist.head is empty,chn %d only support %d pic\n", chn, NR_PIC);
	return -1;
}

static int not_created(const struct isp_region *r, int chn, const char *func)
{
	if (r->created)
		return 0;
	LOGE(TAG, "%s, the chn%d region %d hasn't been created\n", func, chn, r->handle);
	return 1;
}

/* The picture is copied; it is not shown before IMP_OSD_ShowRgn_ISP(). */
int IMP_OSD_SetRgnAttr_PicISP(int chn, int handle, IMPIspOsdAttrAsm *a)
{
	const isp_osd_pic *new;
	isp_osd_pic *old;
	struct isp_region *r;
	IMPFrameInfo f;
	char *image;
	int size, ret = -1;

	if (BAD_PLACE(chn, handle))
		return -1;
	if (!a) {
		LOGE(TAG, "[%s][%d] prAttr Invalidate param\n", __func__, __LINE__);
		return -1;
	}
	memset(&f, 0, sizeof f);
	if (fsgetframeparam(FRAME_CHN(chn), &f) < 0) {
		LOGE(TAG, "[%s][%d]  get frame param err\n", __func__, __LINE__);
		return -1;
	}
	new = &a->stsinglepicAttr.pic;
	if ((unsigned)new->osd_top + new->osd_height > f.height || (unsigned)new->osd_left + new->osd_width > f.width) {
		LOGE(TAG, "[%s][%d]  WRNING!!!(top:%d+osdh:%d)=(%d) (left:%d+osdw:%d)=(%d) frame(w:%d,h:%d)\n", __func__, __LINE__,
			new->osd_top, new->osd_height, new->osd_top + new->osd_height, new->osd_left, new->osd_width, new->osd_left + new->osd_width, f.width, f.height);
		return -1;
	}
	if (not_ready(__func__))
		return -1;
	r = &gisp->chn[chn].rgn[handle];
	pthread_mutex_lock(&gisp->lock);
	if (not_created(r, chn, __func__))
		goto out;
	size = picture_size(new, __func__);
	if (size < 0)
		goto out;
	if (a->type != ISP_OSD_REG_PIC) {
		LOGE(TAG, "%s, the chn%d region %d OSD type(%d) isn't ISP_OSD_REG_PIC\n", __func__, chn, handle, a->type);
		goto out;
	}
	old = &r->attr.stsinglepicAttr.pic;
	image = old->osd_image;
	if (!image) {
		image = (char *)(uintptr_t)osd_mem_alloc(&gisp->mem, size);
		if (!image) {
			LOGE(TAG, "%s,%d:chn%d handle%d malloc pData size=%d failed\n", __func__, __LINE__, chn, handle, size);
			goto out;
		}
	} else if (old->osd_stride * old->osd_height != size) {
		LOGE(TAG, "%s, the chn%d region %d not support changed pic size dynamic,should destroy rgn and recreate\n", __func__, chn, handle);
		goto out;
	}
	if (!new->osd_image)
		memset(image, 0, size);
	else
		memmove(image, new->osd_image, size);
	r->attr = *a;
	old->osd_enable = 0;
	old->osd_image = image;
	follow_moves(gisp);
	ret = 0;
out:
	pthread_mutex_unlock(&gisp->lock);
	return ret;
}

int IMP_OSD_GetRgnAttr_ISPPic(int chn, int handle, IMPIspOsdAttrAsm *a)
{
	if (BAD_PLACE(chn, handle))
		return -1;
	if (!a) {
		LOGE(TAG, "[%s][%d] prAttr Invalidate param\n", __func__, __LINE__);
		return -1;
	}
	if (not_ready(__func__))
		return -1;
	pthread_mutex_lock(&gisp->lock);
	*a = gisp->chn[chn].rgn[handle].attr;
	pthread_mutex_unlock(&gisp->lock);
	return 0;
}

static int overlap(const isp_osd_pic *a, const isp_osd_pic *b)
{
	return a->osd_left < b->osd_left + b->osd_width && b->osd_left < a->osd_left + a->osd_width &&
		a->osd_top < b->osd_top + b->osd_height && b->osd_top < a->osd_top + a->osd_height;
}

/* The ISP cannot draw one picture over another: the one created later is hidden. */
static void hide_overlapping(struct isp_region *r)
{
	struct isp_region *n;

	for (; r; r = r->next)
		for (n = r->next; n; n = n->next) {
			isp_osd_pic *p = &n->attr.stsinglepicAttr.pic;

			if (!r->attr.stsinglepicAttr.pic.osd_enable || !p->osd_enable || !overlap(&r->attr.stsinglepicAttr.pic, p))
				continue;
			LOGE(TAG, "hand%d has changed showflg,positon(%d,%d)(w,h)(%d,%d)\n", n->handle, p->osd_left, p->osd_top, p->osd_width, p->osd_height);
			p->osd_enable = 0;
		}
}

static void show(struct isp_osd *o, int chn, struct isp_region *r, int on)
{
	r->attr.stsinglepicAttr.pic.osd_enable = on;
	hide_overlapping(o->chn[chn].used);
	tell_isp(o, chn);
}

int IMP_OSD_ShowRgn_ISP(int chn, int handle, int on)
{
	struct isp_region *r;
	int ret = -1;

	if (BAD_PLACE(chn, handle) || not_ready(__func__))
		return -1;
	r = &gisp->chn[chn].rgn[handle];
	pthread_mutex_lock(&gisp->lock);
	if (r->created) {
		show(gisp, chn, r, on);
		ret = 0;
	} else {
		LOGE(TAG, "[%s][%d]\trgn is free,can't set showflag\n", __func__, __LINE__);
	}
	pthread_mutex_unlock(&gisp->lock);
	return ret;
}

/* new contents, same size */
int IMP_OSD_UpdateRgnAttrData_ISP(int chn, int handle, IMPIspOsdAttrAsm *a)
{
	struct isp_region *r;
	const isp_osd_pic *new, *old;
	int size, ret = -1;

	if (BAD_PLACE(chn, handle))
		return -1;
	if (!a) {
		LOGE(TAG, "[%s][%d] ISPOSD Invalidate pIspOsdAttrAsme\n", __func__, __LINE__);
		return -1;
	}
	if (not_ready(__func__))
		return -1;
	r = &gisp->chn[chn].rgn[handle];
	new = &a->stsinglepicAttr.pic;
	old = &r->attr.stsinglepicAttr.pic;
	pthread_mutex_lock(&gisp->lock);
	if (!r->created) {
		LOGE(TAG, "[%s][%d]\trgn is free,can't set showflag\n", __func__, __LINE__);
		goto out;
	}
	size = picture_size(new, __func__);
	if (size < 0)
		goto out;
	if (!old->osd_image || !new->osd_image || old->osd_stride * old->osd_height != size) {
		LOGE(TAG, "%s,%d:oldsize(%d) != newsize(%d),can't update\n", __func__, __LINE__, old->osd_stride * old->osd_height, size);
		goto out;
	}
	memmove(old->osd_image, new->osd_image, size);
#ifdef CHIP_T40
	ret = tell_region(gisp, chn, r);
#else
	/* T23: the original passes chx, sensornum and osd_type in place of the format, always to the first sensor */
	ret = tell_format(chn, r);
#endif
out:
	pthread_mutex_unlock(&gisp->lock);
	return ret;
}

int IMP_OSD_DestroyRgn_ISP(int chn, int handle)
{
	struct isp_region *r;

	if (BAD_PLACE(chn, handle) || not_ready(__func__))
		return -1;
	r = &gisp->chn[chn].rgn[handle];
	pthread_mutex_lock(&gisp->lock);
	if (r->created) {
		char *image = r->attr.stsinglepicAttr.pic.osd_image;

		/* on T40 the original leaves it shown, and the ISP reads memory that is free */
		if (r->attr.stsinglepicAttr.pic.osd_enable)
			show(gisp, chn, r, 0);
		remove_from(&gisp->chn[chn].used, r);
		append(&gisp->chn[chn].free, r);
		r->created = 0;
		if (image)
			osd_mem_free(&gisp->mem, (uint32_t)(uintptr_t)image);
		memset(&r->attr, 0, sizeof r->attr);
	}
	pthread_mutex_unlock(&gisp->lock);
	return 0;
}
#endif
