// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Metadata of buffers: picture planes, stream sections, picture type, rate control */
#include "enc_front.h"

static bool free_meta(AL_TMetaData *m)
{
	Rtos_Free(m);
	return true;
}

/* ---- planes of a picture ---- */
static AL_TMetaData *clone_pixmap(AL_TMetaData *m)
{
	return (AL_TMetaData *)AL_PixMapMetaData_Clone((AL_TPixMapMetaData *)m);
}

bool AL_PixMapMetaData_AddPlane(AL_TPixMapMetaData *m, AL_TPlane plane, AL_EPlaneId id)
{
#if ENC_T41
	AL_TPicFormat f;

	if (!AL_GetPicFormat(m->tFourCC, &f))
		return false;
#endif
	m->tPlanes[id] = plane;
	return true;
}

AL_TPixMapMetaData *AL_PixMapMetaData_CreateEmpty(TFourCC fourcc)
{
	AL_TPixMapMetaData *m = Rtos_Malloc(sizeof(*m));
	int i;

	if (!m)
		return NULL;
	*m = (AL_TPixMapMetaData){
		.tMeta = { AL_META_TYPE_PIXMAP, free_meta, clone_pixmap },
		.tFourCC = fourcc,
	};
	for (i = 0; i < AL_PLANE_MAX_ENUM; i++)
		m->tPlanes[i].iChunkIdx = -1;
	return m;
}

AL_TPixMapMetaData *AL_PixMapMetaData_Clone(const AL_TPixMapMetaData *m)
{
	AL_TPixMapMetaData *c = AL_PixMapMetaData_CreateEmpty(m->tFourCC);

	if (c)		/* not checked in the original */
		*c = *m;
	return c;
}

/* ---- sections of a stream ---- */
static bool destroy_stream(AL_TMetaData *m)
{
	Rtos_Free(((AL_TStreamMetaData *)m)->pSections);
	Rtos_Free(m);
	return true;
}

static AL_TMetaData *clone_stream(AL_TMetaData *m)
{
	return (AL_TMetaData *)AL_StreamMetaData_Clone((AL_TStreamMetaData *)m);
}

AL_TStreamMetaData *AL_StreamMetaData_Create(uint16_t max_sections)
{
	AL_TStreamMetaData *m;

	if (!max_sections)
		return NULL;
	m = Rtos_Malloc(sizeof(*m));
	if (!m)
		return NULL;
	*m = (AL_TStreamMetaData){
		.tMeta = { AL_META_TYPE_STREAM, destroy_stream, clone_stream },
		.uMaxNumSection = max_sections,
		.pSections = Rtos_Malloc(max_sections * sizeof(AL_TStreamSection)),
	};
	if (!m->pSections) {
		Rtos_Free(m);
		return NULL;
	}
	return m;
}

AL_TStreamMetaData *AL_StreamMetaData_Clone(const AL_TStreamMetaData *m)
{
	AL_TStreamMetaData *c = AL_StreamMetaData_Create(m->uMaxNumSection);

	if (!c)		/* not checked in the original */
		return NULL;
	c->uTemporalID = m->uTemporalID;
	c->uNumSection = m->uNumSection;
	Rtos_Memcpy(c->pSections, m->pSections, m->uNumSection * sizeof(*m->pSections));
	return c;
}

int AL_StreamMetaData_AddSection(AL_TStreamMetaData *m, uint32_t offset, uint32_t length,
				 int32_t unk0c, int32_t unk10, uint32_t flags)
{
	int i = m->uNumSection;

	if (i >= m->uMaxNumSection)
		return -1;
	m->pSections[i] = (AL_TStreamSection){ offset, length, flags, unk0c, unk10 };
	m->uNumSection++;
	return i;
}

bool AL_StreamMetaData_SetSectionFlags(AL_TStreamMetaData *m, uint16_t i, uint32_t flags)
{
	assert(m && i < m->uNumSection);
	m->pSections[i].eFlags = flags;
	return true;
}

void AL_StreamMetaData_ClearAllSections(AL_TStreamMetaData *m)
{
	assert(m);
	m->uNumSection = 0;
}

#if ENC_T41
/* -1: none */
int AL_StreamMetaData_GetLastSectionOfFlag(const AL_TStreamMetaData *m, uint32_t flag)
{
	int i;

	assert(m);
	for (i = m->uNumSection - 1; i >= 0; i--)
		if (m->pSections[i].eFlags & flag)
			break;
	return i;
}

/* A prefix goes behind the last one or the parameter sets, a suffix to the end */
int AL_StreamMetaData_AddSeiSection(AL_TStreamMetaData *m, bool prefix, uint32_t offset,
				    uint32_t length, int32_t unk0c)
{
	int i, at;

	if (!prefix)
		return AL_StreamMetaData_AddSection(m, offset, length, unk0c, -1, 0);
	at = AL_StreamMetaData_GetLastSectionOfFlag(m, AL_SECTION_SEI_PREFIX_FLAG);
	if (at < 0)
		at = AL_StreamMetaData_GetLastSectionOfFlag(m, AL_SECTION_CONFIG_FLAG);
	if (m->uNumSection >= m->uMaxNumSection)
		return -1;
	at++;
	for (i = m->uNumSection; i > at; i--)
		m->pSections[i] = m->pSections[i - 1];
	m->pSections[at] = (AL_TStreamSection){ offset, length, AL_SECTION_SEI_PREFIX_FLAG, unk0c, -1 };
	m->uNumSection++;
	return at;
}

/* end of the farthest section */
uint32_t AL_StreamMetaData_GetUnusedStreamPart(const AL_TStreamMetaData *m)
{
	uint32_t end = 0;
	int i;

	for (i = 0; i < m->uNumSection; i++)
		end = MAX(end, m->pSections[i].uOffset + m->pSections[i].uLength);
	return end;
}
#endif

/* ---- type of a picture ---- */
static AL_TMetaData *clone_picture(AL_TMetaData *m)
{
	return (AL_TMetaData *)AL_PictureMetaData_Clone((AL_TPictureMetaData *)m);
}

AL_TPictureMetaData *AL_PictureMetaData_Create(void)
{
	AL_TPictureMetaData *m = Rtos_Malloc(sizeof(*m));

	if (m)
		*m = (AL_TPictureMetaData){
			.tMeta = { AL_META_TYPE_PICTURE, free_meta, clone_picture },
			.eType = AL_SLICE_MAX_ENUM,
		};
	return m;
}

AL_TPictureMetaData *AL_PictureMetaData_Clone(const AL_TPictureMetaData *m)
{
	AL_TPictureMetaData *c = m ? AL_PictureMetaData_Create() : NULL;

	if (c)
		*c = *m;
	return c;
}

