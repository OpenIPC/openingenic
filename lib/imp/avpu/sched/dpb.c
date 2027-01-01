// SPDX-License-Identifier: MIT
/* Decoded picture buffer of the encoder and the reference lists of a picture (H.264 8.2.4, 8.2.5; H.265 8.3) */
#include "sched.h"

#define MAX_LIST 16

static void array_remove(struct dpb_pic **a, int n, const struct dpb_pic *p)
{
	int i;

	for (i = 0; i < n && a[i] != p; i++)
		;
	for (; i < n - 1; i++)
		a[i] = a[i + 1];
}

static bool is_used(const struct dpb *d, const struct dpb_pic *p)
{
	int i;

	for (i = 0; i < d->used; i++)
		if (d->by_age[i] == p)
			return true;
	return false;
}

static struct dpb_pic *new_pic(struct dpb *d)
{
	int i;

	for (i = 0; i < MAX_REC; i++)
		if (!is_used(d, &d->pic[i]))
			return &d->pic[i];
	return NULL;
}

static void insert(struct dpb *d, struct dpb_pic *p)
{
	int i;

	d->by_age[d->used] = p;
	for (i = d->used; i > 0 && d->by_poc[i - 1]->poc > p->poc; i--)
		d->by_poc[i] = d->by_poc[i - 1];
	d->by_poc[i] = p;
	d->used++;
}

static void remove_pic(struct dpb *d, struct dpb_pic *p)
{
	array_remove(d->by_age, d->used, p);
	array_remove(d->by_poc, d->used, p);
	d->used--;
	d->release(d->user, p->buf);
}

static void unuse_ref(struct dpb *d, struct dpb_pic *p)
{
	p->ref = false;
	if (!p->lt && !p->keep)
		d->num_refs--;
}

static void drop_ref(struct dpb *d, struct dpb_pic *p)
{
	p->lt = p->keep = false;
	unuse_ref(d, p);
}

/* Shows the next picture; frees it if nobody refers to it, with force long-term ones, too. */
static void bump(struct dpb *d, bool force)
{
	struct dpb_pic *p = d->by_poc[0];
	int i;

	for (i = 0; i < d->used; i++) {
		if (d->by_poc[i]->output) {
			p = d->by_poc[i];
			break;
		}
	}
	p->output = false;
	if (!p->ref && (!p->lt || force))
		remove_pic(d, p);
}

static void remove_unused(struct dpb *d, bool all)
{
	int i = 0;

	while (i < d->used) {
		struct dpb_pic *p = d->by_age[i];

		if (p->output || p->ref || p->lt || p->keep)
			i++;
		else
			remove_pic(d, p);
	}
	while (all && d->used)
		bump(d, true);
}

/* the short-term one to go first; a long-term one if it is the only one left */
static struct dpb_pic *oldest_ref(const struct dpb *d)
{
	struct dpb_pic *lt = NULL;
	int i;

	for (i = 0; i < d->used; i++) {
		struct dpb_pic *p = d->by_age[i];

		if (p->ref && !p->lt)
			return p;
		if (!lt && (p->ref || p->lt))
			lt = p;
	}
	return lt;
}

static struct dpb_pic *ref_by_frame_num(const struct dpb *d, int32_t frame_num)
{
	int i;

	for (i = 0; i < d->used; i++)
		if (d->by_age[i]->ref && d->by_age[i]->frame_num == frame_num)
			return d->by_age[i];
	return NULL;
}

static struct dpb_pic *find_poc(const struct dpb *d, int32_t poc)
{
	int i;

	for (i = 0; i < d->used; i++)
		if (d->by_poc[i]->poc == poc)
			return d->by_poc[i];
	return NULL;
}

void dpb_init(struct dpb *d, uint32_t codec, int max, int max_refs, void (*acquire)(void *, uint8_t),
	      void (*release)(void *, uint8_t), void *user)
{
	memset(d, 0, sizeof(*d));
	d->codec = codec;
	d->max = max;
	d->max_refs = max_refs;
	d->mmco_frame_num = -1;
	d->acquire = acquire;
	d->release = release;
	d->user = user;
}

void dpb_flush(struct dpb *d)
{
	while (d->used)
		remove_pic(d, d->by_poc[0]);
	d->num_refs = 0;
}

/* The oldest reference goes when a new one comes; HEVC has the reference picture set for that, but not with a ring. */
static bool is_sliding(const struct dpb *d)
{
#if ENC_T41
	if (d->ring)
		return true;
#endif
	return d->codec == AL_CODEC_AVC;
}

static void add_avc_ref(struct dpb *d, bool idr)
{
	struct dpb_pic *old;

	if (idr) {
		while (d->num_refs > 0 && (old = oldest_ref(d)))
			drop_ref(d, old);
		d->max_frame_num = 0;
	} else if (d->num_refs >= d->max_refs) {
		old = NULL;
		if (d->mmco_frame_num != -1)
			old = ref_by_frame_num(d, d->mmco_frame_num);
		if (!old)
			old = oldest_ref(d);
		if (old)
			drop_ref(d, old);
	}
}

static struct dpb_pic *next_output(const struct dpb *d)
{
	int i;

	for (i = 0; i < d->used; i++)
		if (d->by_poc[i]->output)
			return d->by_poc[i];
	return NULL;
}

static void push(struct dpb *d, const AL_TPictureInfo *info, uint8_t buf)
{
	bool idr = info->uFlags & AL_PICT_INFO_IS_IDR;
	bool ref = info->uFlags & AL_PICT_INFO_IS_REF;
	int limit = d->codec == AL_CODEC_HEVC ? d->max : d->max - 1;
	struct dpb_pic *p = new_pic(d);
	int i;

	if (!p)
		return;
	p->poc = info->iPOC;
	p->frame_num = info->iFrameNum;
	p->type = info->eType;
	p->ref = ref;
	p->output = true;
	p->lt = info->eMarking == AL_REF_LONG_TERM;
	p->keep = false;
	p->buf = buf;
	if (p->lt)
		for (i = 0; i < d->used; i++)
			if (d->by_age[i]->lt)
				drop_ref(d, d->by_age[i]);
	d->acquire(d->user, buf);

	if (ref) {
		if (is_sliding(d))
			add_avc_ref(d, idr);
		d->num_refs++;
		if (info->iFrameNum > d->max_frame_num)
			d->max_frame_num = info->iFrameNum;
	}
	if (is_sliding(d))
		remove_unused(d, idr);
	if (ref) {
		while (d->used >= limit || (idr && d->used)) {
			int before = d->used;

			bump(d, idr);
			if (d->used == before && !next_output(d))
				break;
		}
		if (d->used < MAX_REC)
			insert(d, p);
		return;
	}
	while (d->used >= limit) {
		struct dpb_pic *next = next_output(d);

		if (!next || p->poc < next->poc) {
			/* shown at once */
			d->release(d->user, buf);
			return;
		}
		bump(d, false);
	}
	insert(d, p);
}

void dpb_push(struct dpb *d, const AL_TPictureInfo *info, uint8_t buf)
{
	push(d, info, buf);
#if ENC_T41
	/* a picture of the ring has to be shown before the next one overwrites it */
	if (d->ring && d->used)
		bump(d, info->uFlags & AL_PICT_INFO_IS_IDR);
#endif
}

/* All references, from the last in output order to the first */
void dpb_avail_refs(const struct dpb *d, const AL_TPictureInfo *pic, struct avail_refs *out)
{
	int i, n = 0;

	memset(out, 0, sizeof(*out));
	if (d->codec == AL_CODEC_AVC && pic->eType == AL_SLICE_I)
		return;
	for (i = d->used - 1; i >= 0; i--) {
		/* T41 begins with the last one coded, before that it was the last one shown */
		const struct dpb_pic *p = ENC_T41 ? d->by_age[i] : d->by_poc[i];

		if (!p->ref && !p->lt && !p->keep)
			continue;
		out->poc[n] = p->poc;
		out->marking[n] = p->lt;
		out->pic_struct[n] = p->type;
		n++;
		if (p->lt)
			out->nr_long++;
		else
			out->nr_short++;
	}
}

static bool has_poc(const struct poc_list *l, int32_t poc)
{
	int i;

	for (i = 0; i < l->n; i++)
		if (l->poc[i] == poc)
			return true;
	return false;
}

static void output_up_to(struct dpb *d, int32_t poc)
{
	int i;

	for (i = 0; i < d->used && d->by_poc[i]->poc <= poc; i++)
		d->by_poc[i]->output = false;
}

/* the reference picture set tells what stays (H.265 8.3.2) */
void dpb_update_hevc(struct dpb *d, const struct ref_pic_set *set)
{
	int i;

	for (i = 0; i < d->used; i++) {
		struct dpb_pic *p = d->by_poc[i];

		p->keep = has_poc(&set->keep, p->poc);
		if (!p->keep && !has_poc(&set->before, p->poc) && !has_poc(&set->long_term, p->poc)) {
			unuse_ref(d, p);
			output_up_to(d, p->poc);
		} else if (set->keep.n && p->poc == set->keep.poc[0]) {
			unuse_ref(d, p);
		} else {
			p->ref = true;
		}
	}
	remove_unused(d, false);
}

/*
 * AVC drops the oldest reference by itself. If the GOP manager gives up another one, a command in the slice header
 * has to name it (H.264 8.2.5.4): returns its frame_num or -1. T40 sends it only with long-term pictures around, but
 * then for the oldest one, too.
 */
int32_t dpb_check_mmco(struct dpb *d, const AL_TPictureInfo *pic, const struct ref_pic_set *set)
{
	const uint32_t kind = AL_PICT_INFO_IS_IDR | AL_PICT_INFO_IS_REF;
	bool is_lt = pic->eMarking == AL_REF_LONG_TERM, oldest = true, name_oldest = false;
	int i;

	d->mmco_frame_num = -1;
	if (d->codec != AL_CODEC_AVC || (pic->uFlags & kind) != AL_PICT_INFO_IS_REF || d->num_refs < d->max_refs)
		return -1;
#if ENC_T31
	if (is_lt)
		return -1;
#elif ENC_T41
	/* T41: also the first long-term picture has to name the one that makes room */
	for (i = 0; i < d->used; i++)
		if (is_lt && d->by_poc[i]->lt)
			return -1;
	name_oldest = is_lt;
#else
	{
		bool have_lt = false;

		for (i = 0; i < d->used; i++)
			have_lt |= d->by_poc[i]->lt;
		if (!is_lt && !have_lt)
			return -1;
		name_oldest = !is_lt || !have_lt;
	}
#endif
	for (i = 0; i < d->used; i++) {
		const struct dpb_pic *p = d->by_age[i];

		if (!p->ref || p->lt)
			continue;
		if (!has_poc(&set->keep, p->poc) && !has_poc(&set->before, p->poc)) {
			if (!oldest || name_oldest)
				d->mmco_frame_num = p->frame_num;
			break;
		}
		oldest = false;
	}
	return d->mmco_frame_num;
}

uint32_t dpb_ref_mode(const struct dpb *d, int32_t poc)
{
	const struct dpb_pic *p = find_poc(d, poc);

	return p ? p->lt : AL_REF_NONE;
}

uint8_t dpb_find_buf(const struct dpb *d, int32_t poc)
{
	const struct dpb_pic *p = find_poc(d, poc);

	return p ? p->buf : NO_BUF;
}

/* List 0 holds all references that the current picture may use, whatever their order. */
bool dpb_is_listed(const struct dpb *d, int32_t poc)
{
	const struct dpb_pic *p = find_poc(d, poc);

	return p && p->ref && !p->keep;
}

/* ---- reference lists */
struct ref_list {
	const struct dpb_pic *pic[MAX_LIST];
	int n;
};

static void list_add(struct ref_list *l, const struct dpb_pic *p, bool lt)
{
	if (p->ref && !p->keep && p->lt == lt && l->n < MAX_LIST)
		l->pic[l->n++] = p;
}

/* nearest first: pictures before the current one, then those after it, or the other way round; long-term at the end */
static void list_by_poc(const struct dpb *d, int32_t poc, bool forward, struct ref_list *l)
{
	int first_after, i, lt;

	for (first_after = 0; first_after < d->used && d->by_poc[first_after]->poc <= poc; first_after++)
		;
	l->n = 0;
	for (lt = 0; lt < 2; lt++) {
		if (forward)
			for (i = first_after; i < d->used; i++)
				list_add(l, d->by_poc[i], lt);
		for (i = first_after - 1; i >= 0; i--)
			list_add(l, d->by_poc[i], lt);
		if (!forward)
			for (i = first_after; i < d->used; i++)
				list_add(l, d->by_poc[i], lt);
	}
}

static void list_by_age(const struct dpb *d, struct ref_list *l)
{
	int i, lt;

	l->n = 0;
	for (lt = 0; lt < 2; lt++)
		for (i = d->used - 1; i >= 0; i--)
			list_add(l, d->by_age[i], lt);
}

static int list_find(const struct ref_list *l, int32_t poc)
{
	int i;

	for (i = 0; i < l->n; i++)
		if (l->pic[i]->poc == poc)
			return i;
	return -1;
}

/* the same pictures with the given one in front */
static struct ref_list wanted_order(const struct ref_list *l, int32_t first)
{
	struct ref_list out = { .n = 0 };
	int i, head = list_find(l, first);

	if (head >= 0)
		out.pic[out.n++] = l->pic[head];
	for (i = 0; i < l->n; i++)
		if (i != head)
			out.pic[out.n++] = l->pic[i];
	return out;
}

/* H.265 7.3.6.2: list_entry */
static void reorder_hevc(struct ref_list *l, const struct ref_list *want, AL_TRefReorder *cmd)
{
	int i;

	for (i = 0; i < want->n; i++) {
		int from = list_find(l, want->pic[i]->poc);

		cmd->uCmd[i * 2] = from;
		if (from != i)
			cmd->bReorder = true;
	}
	*l = *want;
}

/* H.264 7.3.3.1: ref_pic_list_modification */
static void reorder_avc(const struct dpb *d, struct ref_list *l, const struct ref_list *want, int32_t frame_num,
			AL_TRefReorder *cmd)
{
	int i, j, pred = frame_num;

	for (i = 0; i < l->n; i++) {
		const struct dpb_pic *p = want->pic[i];
		int diff;

		if (!memcmp(&l->pic[i], &want->pic[i], (l->n - i) * sizeof(l->pic[0]))) {
			cmd->bReorder = i != 0;
			cmd->uCmd[i * 2] = 3;
			return;
		}
		for (j = i; j < l->n - 1 && l->pic[j] != p; j++)
			;
		for (; j > i; j--)
			l->pic[j] = l->pic[j - 1];
		l->pic[i] = p;
		if (p->lt) {
			cmd->uCmd[i * 2] = 2;
			cmd->uCmd[i * 2 + 1] = 0;
			continue;
		}
		diff = p->frame_num - pred;
		if (diff > 0) {
			cmd->uCmd[i * 2] = 1;
			cmd->uCmd[i * 2 + 1] = diff - 1;
		} else {
			cmd->uCmd[i * 2] = 0;
			cmd->uCmd[i * 2 + 1] = diff ? -diff - 1 : d->max_frame_num - 1;
		}
		pred = p->frame_num;
	}
	cmd->bReorder = true;
	cmd->uCmd[i * 2] = 3;
}

static bool any_after(const struct ref_list *l, int32_t poc)
{
	int i;

	for (i = 0; i < l->n; i++)
		if (l->pic[i]->poc > poc)
			return true;
	return false;
}

/* whether place 0 of each list is a long-term picture */
static void set_lt_flags(AL_TRefInfo *info, bool l0, bool l1)
{
#if ENC_T41
	info->bRefALongTermFlag = l0;
	info->bRefBLongTermFlag = l1;
#else
	info->uUnk7c[0] = l0;
	info->uUnk7c[1] = l1;
#endif
}

static int32_t first_poc(const struct ref_list *l)
{
	return l->n ? l->pic[0]->poc : 0;
}

/* POCs of a list, -1 behind its end */
static void copy_pocs(int32_t *out, int room, const struct ref_list *l)
{
	int i;

	for (i = 0; i < room; i++)
		out[i] = i < l->n ? l->pic[i]->poc : -1;
}

/*
 * `info` holds the modes and POCs of references A and B, chosen by the GOP manager; the rest is filled in, but for
 * what comes from the vectors of the co-located picture. `pocs`: the first words of the picture's own vectors.
 */
void dpb_ref_info(const struct dpb *d, const AL_TPictureInfo *pic, AL_TRefInfo *info, int32_t *pocs)
{
	const AL_TRefPic *a = &info->tRef[0], *b = &info->tRef[1];
	bool avc = d->codec == AL_CODEC_AVC, is_b = pic->eType == AL_SLICE_B;
	struct ref_list l[2] = { { .n = 0 }, { .n = 0 } }, want;
	int i, room = avc ? MAX_LIST * 2 : MAX_LIST;

	info->tReorder[0].bReorder = info->tReorder[1].bReorder = false;
	copy_pocs(pocs + MAX_LIST, room, &l[1]);
	if (avc && pic->eType == AL_SLICE_P)
		list_by_age(d, &l[0]);
	else
		list_by_poc(d, pic->iPOC, false, &l[0]);
	if (is_b) {
		list_by_poc(d, pic->iPOC, true, &l[1]);
		if (avc && l[0].n >= 2 && l[0].n == l[1].n &&
		    !memcmp(l[0].pic, l[1].pic, l[0].n * sizeof(l[0].pic[0]))) {
			const struct dpb_pic *t = l[1].pic[0];

			l[1].pic[0] = l[1].pic[1];
			l[1].pic[1] = t;
		}
	}
	info->uNumRef[0] = l[0].n;
	info->uNumRef[1] = l[1].n;
	info->iColocPOC = 0;

	if (avc) {
		info->tReorder[0].uCmd[0] = info->tReorder[1].uCmd[0] = 3;
		if (pic->eType != AL_SLICE_P && !is_b)
			return;
		for (i = 0; i <= is_b; i++) {
			if (l[i].n < 2)
				continue;
#if ENC_T41
			/* only two pictures of a P slice's list count: the second one has to be B */
			want = l[i];
			if (!is_b && b->eMode != AL_REF_NONE)
				want = wanted_order(&want, b->iPOC);
			want = wanted_order(&want, info->tRef[i].iPOC);
#else
			want = wanted_order(&l[i], info->tRef[i].iPOC);
#endif
			reorder_avc(d, &l[i], &want, pic->iFrameNum, &info->tReorder[i]);
		}
		info->iColocPOC = first_poc(&l[is_b]);
	} else {
		info->bNoBackwardPred = true;
		if (pic->eType == AL_SLICE_I) {
			info->tReorder[0].uCmd[0] = info->tReorder[1].uCmd[0] = 0;
			set_lt_flags(info, false, false);
			return;
		}
		for (i = 0; i <= is_b; i++) {
			/* a P picture leaves the order alone if B comes first */
			bool keep = !is_b && b->eMode != AL_REF_NONE && first_poc(&l[0]) == b->iPOC;

			want = keep ? l[0] : wanted_order(&l[i], info->tRef[i].iPOC);
			reorder_hevc(&l[i], &want, &info->tReorder[i]);
		}
		if (!is_b)
			info->tReorder[1].uCmd[0] = 3;
		set_lt_flags(info, l[0].n && l[0].pic[0]->lt, l[1].n && l[1].pic[0]->lt);
		if (any_after(&l[0], pic->iPOC) || any_after(&l[1], pic->iPOC))
			info->bNoBackwardPred = false;
		/* iUnk00 is the slice type: an I picture has no vectors */
		info->bColocatedFromL0 = !is_b || b->iUnk00 == AL_SLICE_I || b->iPOC < pic->iPOC;
		info->iColocPOC = first_poc(&l[!info->bColocatedFromL0]);
	}

	copy_pocs(pocs, MAX_LIST, &l[0]);
	copy_pocs(pocs + MAX_LIST, room, &l[1]);
	i = list_find(&l[0], a->iPOC);
	info->uRefIdx[0] = i > 0 ? i : 0;
	i = b->eMode != AL_REF_NONE ? list_find(&l[is_b], b->iPOC) : 0;
	info->uRefIdx[1] = i > 0 ? i : 0;
}
