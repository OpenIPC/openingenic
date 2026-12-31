// SPDX-License-Identifier: MIT
/* Buffers for reconstructed pictures and their motion vectors; the pictures to refer to */
#include "sched.h"

/* prototypes shared with the front end */
typedef struct {
	AL_EPlaneId ePlaneId;
	int32_t iOffset, iPitch;
#if !ENC_T41
	int32_t iUnk0c;
#endif
} AL_TPlaneDescription;
#if ENC_T41
typedef struct {
	int32_t eChromaMode;
	uint8_t uBitDepth;
	uint32_t eStorageMode, eChromaOrder;
	bool bCompressed, b10bPacked;
} AL_TPicFormat;
AL_TPicFormat AL_EncGetRecPicFormat(int32_t chroma, uint8_t depth, bool comp);
int AL_Plane_GetBufferPlanes(uint32_t order, bool compressed, AL_EPlaneId *planes);
void AL_FillPlaneDesc_EncReference(AL_TPlaneDescription *, AL_TDimension, int chroma, uint8_t depth, bool avc,
				   uint8_t lcu_size, uint16_t mv_vrange, uint32_t options);
uint32_t AL_GetAllocSize_EncReference(AL_TDimension, uint8_t depth, uint8_t lcu_size, int chroma, uint32_t options,
				      uint16_t mv_vrange);
int AL_GetEncoderFbcMapSize(int chroma, int width, int height, int align);
void AL_CleanupMemory(void *p, size_t size);
#else
void AL_EncRecBuffer_FillPlaneDesc(AL_TPlaneDescription *, AL_TDimension, int chroma, uint8_t depth, bool align16);
uint32_t AL_GetAllocSize_EncReference(AL_TDimension, uint8_t depth, int chroma, bool comp);
#endif
uint32_t AL_GetAllocSize_MV(AL_TDimension, uint8_t log2_lcu, uint32_t codec);

enum { REC_FMT = 2 };			/* tiled */

/* header of a vector buffer: written by the CPU for the picture that uses it as co-located one */
enum { MV_REF_POC = 0x84 };

/* The only buffer of a ring is free as soon as its picture is done, whatever refers to it. */
static bool is_ring(const struct ref_mngr *m)
{
#if ENC_T41
	return m->ring;
#else
	return false;
#endif
}

static void acquire_cb(void *user, uint8_t id)
{
	if (!is_ring(user))
		ref_mngr_acquire(user, id);
}

static void release_cb(void *user, uint8_t id)
{
	if (!is_ring(user))
		ref_mngr_release(user, id);
}

#if ENC_T41
static void init_planes(struct ref_mngr *m, const AL_TEncChanParam *p)
{
	AL_TPicFormat f = AL_EncGetRecPicFormat(m->chroma, m->bitdepth, m->compressed);
	AL_EPlaneId id[6];
	int i;

	m->num_planes = AL_Plane_GetBufferPlanes(f.eChromaOrder, f.bCompressed, id);
	for (i = 0; i < m->num_planes; i++) {
		AL_TPlaneDescription d = { .ePlaneId = id[i] };

		AL_FillPlaneDesc_EncReference(&d, m->dim, m->chroma, m->bitdepth, m->codec == AL_CODEC_AVC,
					      1 << p->uMaxCuSize, p->uMVVRange, p->eEncOptions);
		m->plane[i].id = d.ePlaneId;
		m->plane[i].offset = d.iOffset;
		m->plane[i].pitch = d.iPitch;
	}
}

/* The records carry these sizes without the ring, too. */
static void init_ring(struct ref_mngr *m, const AL_TEncChanParam *p)
{
	uint32_t options = p->eEncOptions & ~AL_OPT_COMPRESS;
	uint8_t lcu = 1 << p->uMaxCuSize;

	m->pic_y = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, 0, 0, 0, 0);
	m->pic_c = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, 0, m->chroma, 0, 0) - m->pic_y;
	m->ring_y = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, lcu, 0, options, p->uMVVRange);
	m->ring_c = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, lcu, m->chroma, options, p->uMVVRange) -
		    m->ring_y;
	m->step_map = AL_GetEncoderFbcMapSize(m->chroma, m->dim.iWidth, m->dim.iHeight, 16);
	m->ring = p->eEncOptions & AL_OPT_MMA;
	if (m->ring) {
		m->step_mv = m->mv_size;
		m->mv_size *= 2;
	}
}

static uint32_t turn(uint32_t pos, uint32_t step, uint32_t size)
{
	return size ? (pos + step) % size : 0;
}

/* The picture just coded becomes the reference. */
void ref_mngr_next_place(struct ref_mngr *m)
{
	m->ref_y = m->rec_y;
	m->ref_c = m->rec_c;
	m->ref_mv = m->rec_mv;
	m->ref_map = m->rec_map;
	m->rec_y = turn(m->rec_y, m->pic_y, m->ring_y);
	m->rec_c = m->chroma ? turn(m->rec_c, m->pic_c, m->ring_c) : 0;
	m->rec_mv = turn(m->rec_mv, m->step_mv, m->mv_size);
	m->rec_map = turn(m->rec_map, m->step_map, m->step_map * 2);
}
#endif

bool ref_mngr_init(struct ref_mngr *m, const AL_TEncChanParam *p, int max_refs, int dpb_size)
{
	int luma = AL_GET_BITDEPTH_LUMA(p->ePicFormat), chroma = AL_GET_BITDEPTH_CHROMA(p->ePicFormat);

	memset(m, 0, sizeof(*m));
	m->mutex = Rtos_CreateMutex();
	if (!m->mutex)
		return false;
	m->codec = AL_GET_CODEC(p->eProfile);
	m->dim.iWidth = p->uEncWidth;
	m->dim.iHeight = p->uEncHeight;
	m->chroma = AL_GET_CHROMA_MODE(p->ePicFormat);
	m->bitdepth = luma > chroma ? luma : chroma;
	m->compressed = p->eEncOptions & AL_OPT_COMPRESS;
	m->mv_size = AL_GetAllocSize_MV(m->dim, p->uMaxCuSize, m->codec);
#if ENC_T41
	m->rec_size = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, 1 << p->uMaxCuSize, m->chroma, p->eEncOptions,
						   p->uMVVRange);
	if (m->codec != AL_CODEC_JPEG) {
		init_planes(m, p);
		init_ring(m, p);
	}
#else
	m->rec_size = AL_GetAllocSize_EncReference(m->dim, m->bitdepth, m->chroma, m->compressed);
#endif
	dpb_init(&m->dpb, m->codec, dpb_size, max_refs, acquire_cb, release_cb, m);
#if ENC_T41
	m->dpb.ring = m->ring;
#endif
	return true;
}

void ref_mngr_deinit(struct ref_mngr *m)
{
	Rtos_DeleteMutex(m->mutex);
}

/* The original takes and returns the numbers in part outside the lock. */
static void free_id(struct ref_mngr *m, uint8_t id)
{
	m->free[(m->first + m->num_free) % MAX_REC] = id;
	m->num_free++;
}

bool ref_mngr_add(struct ref_mngr *m, AL_PADDR phys, AL_VADDR virt, size_t size)
{
	bool ok;

	Rtos_GetMutex(m->mutex);
	ok = m->num < MAX_REC && size >= m->rec_size + m->mv_size;
	if (ok) {
		m->phys[m->num] = phys;
		m->virt[m->num] = virt;
		m->refs[m->num] = 0;
		free_id(m, m->num++);
#if ENC_T41
		if (m->ring)
			AL_CleanupMemory(virt, size);
#endif
	}
	Rtos_ReleaseMutex(m->mutex);
	return ok;
}

uint8_t ref_mngr_get_new(struct ref_mngr *m)
{
	uint8_t id = NO_BUF;

	Rtos_GetMutex(m->mutex);
	if (m->num_free) {
		id = m->free[m->first];
		m->first = (m->first + 1) % MAX_REC;
		m->num_free--;
		m->refs[id] = 1;
	}
	Rtos_ReleaseMutex(m->mutex);
#if ENC_T41
	if (id != NO_BUF && !m->ring)
		AL_CleanupMemory(m->virt[id], m->rec_size + m->mv_size);
#endif
	return id;
}

void ref_mngr_acquire(struct ref_mngr *m, uint8_t id)
{
	if (id == NO_BUF)
		return;
	Rtos_GetMutex(m->mutex);
	m->refs[id]++;
	Rtos_ReleaseMutex(m->mutex);
}

void ref_mngr_release(struct ref_mngr *m, uint8_t id)
{
	if (id == NO_BUF)
		return;
	Rtos_GetMutex(m->mutex);
	if (--m->refs[id] == 0)
		free_id(m, id);
	Rtos_ReleaseMutex(m->mutex);
}

#if ENC_T41
void ref_mngr_frame_addrs(struct ref_mngr *m, uint8_t id, bool rec, AL_TFrmBufAddrs *a)
{
	uint32_t map = rec ? m->rec_map : m->ref_map;
	int i;

	memset(a, 0, sizeof(*a));
	if (id == NO_BUF)
		return;
	for (i = 0; i < m->num_planes; i++) {
		AL_PADDR phys = m->phys[id] + m->plane[i].offset;

		switch (m->plane[i].id) {
		case AL_PLANE_Y:
			a->pY = phys;
			break;
		case AL_PLANE_U:
		case AL_PLANE_UV:
			a->pUV = phys;
			break;
		case AL_PLANE_V:
			a->pV = phys;
			break;
		case AL_PLANE_MAP_Y:
			a->pMap_Y = phys + map;
			break;
		case AL_PLANE_MAP_U:
		case AL_PLANE_MAP_UV:
			a->pMap_UV = phys + map;
			break;
		case AL_PLANE_MAP_V:
			a->pMap_V = phys + map;
			break;
		default:
			break;
		}
	}
}

AL_PADDR ref_mngr_mv_addr(struct ref_mngr *m, uint8_t id, bool rec, AL_VADDR *virt)
{
	uint32_t offset = m->rec_size + (rec ? m->rec_mv : m->ref_mv);

	if (virt)
		*virt = id == NO_BUF ? NULL : m->virt[id] + offset;
	return id == NO_BUF ? 0 : m->phys[id] + offset;
}

void ref_mngr_fill_rec(struct ref_mngr *m, uint8_t id, AL_TPicBufAddrs *a)
{
	int i;

	ref_mngr_frame_addrs(m, id, true, &a->tRec);
	a->tRecInfo = (AL_TFrmBufInfo){ .uBitDepth = m->bitdepth, .uFmt = REC_FMT };
	for (i = 0; i < m->num_planes; i++) {
		if (m->plane[i].id == AL_PLANE_Y)
			a->tRecInfo.uPitch = m->plane[i].pitch;
		else if (m->plane[i].id == AL_PLANE_U || m->plane[i].id == AL_PLANE_UV)
			a->tRecInfo.uPitchUV = m->plane[i].pitch;
		else if (m->plane[i].id == AL_PLANE_MAP_Y)
			a->tRecInfo.uMapPitch = m->plane[i].pitch;
	}
}
#else
static AL_TPlaneDescription plane(const struct ref_mngr *m, AL_EPlaneId id)
{
	AL_TPlaneDescription d = { .ePlaneId = id };

	AL_EncRecBuffer_FillPlaneDesc(&d, m->dim, m->chroma, m->bitdepth, m->codec == AL_CODEC_AVC);
	return d;
}

void ref_mngr_frame_addrs(struct ref_mngr *m, uint8_t id, AL_PADDR *y, AL_PADDR *uv)
{
	*y = *uv = 0;
	if (id == NO_BUF)
		return;
	*y = m->phys[id] + plane(m, AL_PLANE_Y).iOffset;
	*uv = m->phys[id] + plane(m, AL_PLANE_UV).iOffset;
}

AL_PADDR ref_mngr_map_addr(struct ref_mngr *m, uint8_t id)
{
	return id == NO_BUF ? 0 : m->phys[id] + plane(m, AL_PLANE_MAP_Y).iOffset;
}

AL_PADDR ref_mngr_mv_addr(struct ref_mngr *m, uint8_t id, bool rec, AL_VADDR *virt)
{
	if (virt)
		*virt = id == NO_BUF ? NULL : m->virt[id] + m->rec_size;
	return id == NO_BUF ? 0 : m->phys[id] + m->rec_size;
}

void ref_mngr_fill_rec(struct ref_mngr *m, uint8_t id, AL_TPicBufAddrs *a)
{
	ref_mngr_frame_addrs(m, id, &a->pRec_Y, &a->pRec_UV);
#if ENC_T31
	a->uRecIs10bits = m->bitdepth > 8;
#else
	a->uRecIs10bits = m->bitdepth;
	a->uRecPitchUV = plane(m, AL_PLANE_UV).iPitch;
#endif
	a->uRecPitch = plane(m, AL_PLANE_Y).iPitch;
	a->uRecFmt = REC_FMT;
	a->uRecMapPitch = m->compressed ? plane(m, AL_PLANE_MAP_Y).iPitch : 0;
}
#endif

void ref_mngr_ref_info(struct ref_mngr *m, const AL_TPictureInfo *pic, AL_TRefInfo *info, int32_t *pocs)
{
	AL_VADDR mv = NULL;
	int i;

	dpb_ref_info(&m->dpb, pic, info, pocs);
	info->iColocRefPOC[0] = info->iColocRefPOC[1] = -1;
	if (pic->eType != AL_SLICE_I)
		ref_mngr_mv_addr(m, dpb_find_buf(&m->dpb, info->iColocPOC), false, &mv);
	if (mv)
		memcpy(info->iColocRefPOC, mv + MV_REF_POC, sizeof(info->iColocRefPOC));
	for (i = 0; i < 2; i++)
		info->bColocRefIsLT[i] = dpb_ref_mode(&m->dpb, info->iColocRefPOC[i]) == AL_REF_LONG_TERM;
	info->bColocRef0InL0 = mv && dpb_is_listed(&m->dpb, info->iColocRefPOC[0]);
#if ENC_T41
	info->uUnk8c = 0;
#else
	info->uUnk84 = 0;
#endif
}
