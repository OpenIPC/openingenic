// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Parameter sets, SEI and filler data in the stream buffer, and its list of sections */
#include "enc_ctx.h"
#include "enc_bits.h"

#define MAX_NALS	8

typedef struct {
	uint8_t bytes[2];
	int size;
} AL_TNalHeader;

typedef struct {
	AL_TNalHeader (*GetNalHeader)(uint8_t nut, uint8_t ref_idc, uint8_t layer, uint8_t temp_id);
	uint8_t spsNut;
	uint8_t ppsNut;
	uint8_t audNut;
	uint8_t fdNut;
	uint8_t seiPrefixNut;
	uint8_t uStartCode4;	/* from this type on, start codes have 4 bytes ... */
	uint8_t uStartCode3;	/* ... up to this one */
} AL_TNuts;

typedef struct {
	const AL_TVps *vps;
	const AL_TSps *sps;
	const AL_TPps *pps;
	const AL_TEncPicStatus *status;
	const AL_TEncSettings *settings;
	uint32_t uSeiFlags;
	uint32_t uInitialDelay;
	uint32_t uRemovalDelay;
	int8_t iNumSlices;
} AL_TNalsData;

typedef struct {
	const AL_TRbspWriter *writer;
	const AL_TNuts *nuts;
	AL_TBitStreamLite bs;		/* over the header area */
	AL_TStreamMetaData *meta;
	uint8_t uTempId;
	uint32_t eStartCode;		/* T41: 1: always 3 bytes, 2: always 4 */
} AL_TNalSink;

typedef void (*AL_PFN_WriteNal)(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d);

/* ---- payloads ---- */
static void write_aud(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
#if ENC_T41
	AL_TAud aud = { d->status->eType };

	w->WriteAUD(bs, &aud);
#else
	w->WriteAUD(bs, d->status->eType);
#endif
}

static void write_vps(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	w->WriteVPS(bs, d->vps);
}

static void write_sps(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	w->WriteSPS(bs, d->sps, 0);
}

static void write_pps(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	w->WritePPS(bs, d->pps);
}

static void write_sei_aps(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	w->WriteSEI_ActiveParameterSets(bs, &d->vps->HevcVPS, d->sps);
}

static void write_sei(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	const AL_TEncPicStatus *st = d->status;

	if (d->uSeiFlags & AL_SEI_BP)
		w->WriteSEI_BufferingPeriod(bs, d->sps, d->uInitialDelay, 0);
	if (d->uSeiFlags & AL_SEI_RP)
		w->WriteSEI_RecoveryPoint(bs, st->iRecoveryCnt);
	if (d->uSeiFlags & AL_SEI_PT)
		w->WriteSEI_PictureTiming(bs, d->sps, d->uRemovalDelay, st->uDpbOutputDelay,
					  st->ePicStruct);
	AL_RbspEncoding_CloseSEI(bs);
}

#if ENC_T40
static void write_sei_user_data(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	const AL_TEncSettings *s = d->settings;

	w->WriteSEI_UserDataUnregistered(bs, s->pUserDataUuid, s->pUserData, s->iUserDataSize);
}
#else
static void write_sei_slices(const AL_TRbspWriter *w, AL_TBitStreamLite *bs, const AL_TNalsData *d)
{
	/* user data: the number of slices, for a receiver that starts before the end of the picture */
	static const uint8_t uuid[16] = { 0xb1, 0xe1, 0x67, 0xa4, 0xd9, 0xca, 0x11, 0xe7,
					  0xb1, 0x9b, 0x00, 0x50, 0xc2, 0x49, 0x00, 0x48 };
	uint8_t id[16];

	Rtos_Memcpy(id, uuid, sizeof(id));
	w->WriteSEI_UserDataUnregistered(bs, id, d->iNumSlices);
}
#endif

/* ---- NAL units ---- */
static void write_byte(AL_TBitStreamLite *bs, uint8_t b)
{
	AL_BitStreamLite_PutBits(bs, 8, b);
}

static int bytes_written(AL_TBitStreamLite *bs)
{
	return AL_BitStreamLite_GetBitsCount(bs) / 8;
}

static void write_header(const AL_TNalSink *k, AL_TBitStreamLite *bs, uint8_t nut, uint8_t ref_idc)
{
	AL_TNalHeader h = k->nuts->GetNalHeader(nut, ref_idc, 0, k->uTempId);
	int i;

	if (k->eStartCode ? k->eStartCode == 2 : nut >= k->nuts->uStartCode4 && nut <= k->nuts->uStartCode3)
		write_byte(bs, 0);
	write_byte(bs, 0);
	write_byte(bs, 0);
	write_byte(bs, 1);
	for (i = 0; i < h.size; i++)
		write_byte(bs, h.bytes[i]);
}

static void add_section(AL_TStreamMetaData *meta, uint32_t offset, uint32_t size, int nut, int unk,
			uint32_t flags)
{
	int id = AL_StreamMetaData_AddSection(meta, offset, size, nut, unk, flags);

	assert(id >= 0);
	(void)id;
}

static void write_nal(AL_TNalSink *k, AL_PFN_WriteNal write, const AL_TNalsData *d, uint8_t nut,
		      uint8_t ref_idc, uint32_t flags)
{
	uint8_t buf[ENC_HEADER_SIZE];
	AL_TBitStreamLite rbsp;
	int i, size, zeros = 0, start = bytes_written(&k->bs);

	AL_BitStreamLite_Init(&rbsp, buf, sizeof(buf));
	write(k->writer, &rbsp, d);
	size = (AL_BitStreamLite_GetBitsCount(&rbsp) + 7) / 8;

	write_header(k, &k->bs, nut, ref_idc);
	for (i = 0; !rbsp.isOverflow && i < size; i++) {
		if (zeros >= 2 && buf[i] <= 3) {
			write_byte(&k->bs, 3);		/* emulation prevention */
			zeros = 0;
		}
		write_byte(&k->bs, buf[i]);
		zeros = buf[i] ? 0 : zeros + 1;
	}
	/* the area is large enough for all parameter sets the settings allow */
	assert(!rbsp.isOverflow && !k->bs.isOverflow);
	add_section(k->meta, start, bytes_written(&k->bs) - start, nut, -1, flags);
}

static uint32_t sei_flags(const AL_TEncPicStatus *st)
{
	uint32_t flags = AL_SEI_PT;

	if (st->eType == AL_SLICE_I)
		flags |= AL_SEI_BP | (st->bIsIDR ? 0 : AL_SEI_RP);
	else if (st->iRecoveryCnt)
		flags |= AL_SEI_RP;
	return flags;
}

/* returns the bytes written, at most what fits */
static int write_filler(const AL_TNalSink *k, AL_TBitStreamLite *bs, int size, bool mark)
{
	int start = bytes_written(bs), num;

	write_header(k, bs, k->nuts->fdNut, 0);
	num = MIN(size - (bytes_written(bs) - start), bs->iMaxBits / 8 - bytes_written(bs)) - 1;
	if (num > 0) {
		if (mark)	/* the application fills the rest */
			*AL_BitStreamLite_GetCurData(bs) = 0xff;
		else
			Rtos_Memset(AL_BitStreamLite_GetCurData(bs), 0xff, num);
		AL_BitStreamLite_SkipBits(bs, num * 8);
	}
	write_byte(bs, 0x80);
	return bytes_written(bs) - start;
}

static void write_config(AL_TEncCtx *ctx, AL_TNalSink *k, const AL_TEncPicStatus *st, bool pps)
{
	const AL_TEncSettings *s = ctx->pSettings;
	const AL_TNuts *nuts = k->nuts;
	AL_TNalsData d = {
		.vps = &ctx->vps,
		.sps = &ctx->sps,
		.pps = &ctx->pps,
		.status = st,
		.settings = s,
		/* HDR messages have no data in this library */
		.uSeiFlags = s->uEnableSEI & 0xffff & sei_flags(st),
		.uInitialDelay = ctx->uInitialCpbRemovalDelay,
		.uRemovalDelay = ctx->uCpbRemovalDelay,
		.iNumSlices = s->tChParam[0].uNumSlices,
	};

	if (s->bEnableAUD)
		write_nal(k, write_aud, &d, nuts->audNut, 0, AL_SECTION_CONFIG_FLAG);
	if (st->bIsIDR || st->iRecoveryCnt) {
		if (k->writer->WriteVPS)
			write_nal(k, write_vps, &d, 32, 0, AL_SECTION_CONFIG_FLAG);
		write_nal(k, write_sps, &d, nuts->spsNut, 1, AL_SECTION_CONFIG_FLAG);
		pps = true;
	}
	if (pps)
		write_nal(k, write_pps, &d, nuts->ppsNut, 1, AL_SECTION_CONFIG_FLAG);
	if ((d.uSeiFlags & (AL_SEI_BP | AL_SEI_PT)) && k->writer->WriteSEI_ActiveParameterSets)
		write_nal(k, write_sei_aps, &d, nuts->seiPrefixNut, 0, AL_SECTION_SEI_PREFIX_FLAG);
	if (d.uSeiFlags)
		write_nal(k, write_sei, &d, nuts->seiPrefixNut, 0, AL_SECTION_SEI_PREFIX_FLAG);
#if ENC_T40
	if ((s->uEnableSEI & AL_SEI_UDU) && (st->bIsIDR || st->iRecoveryCnt || s->bUserDataAlways))
		write_nal(k, write_sei_user_data, &d, nuts->seiPrefixNut, 0, AL_SECTION_SEI_PREFIX_FLAG);
#else
	if (s->tChParam[0].bSubframeLatency)
		write_nal(k, write_sei_slices, &d, nuts->seiPrefixNut, 0, AL_SECTION_SEI_PREFIX_FLAG);
#endif
}

static void generate_sections(AL_TEncCtx *ctx, const AL_TRbspWriter *writer, const AL_TNuts *nuts,
			      AL_TBuffer *stream, const AL_TEncPicStatus *st, bool write_pps)
{
	const AL_TEncSettings *s = ctx->pSettings;
	AL_TNalSink k = {
		.writer = writer,
		.nuts = nuts,
		.meta = (AL_TStreamMetaData *)AL_Buffer_GetMetaData(stream, AL_META_TYPE_STREAM),
		.uTempId = st->uTempId,
#if ENC_T41
		.eStartCode = s->tChParam[0].eStartCodeBytesAligned,
#endif
	};
	uint8_t *data = AL_Buffer_GetData(stream);
	const AL_TStreamPart *part = (const AL_TStreamPart *)(data + st->uStreamPartOffset);
	uint32_t filler_mode = s->eEnableFillerData;
	bool filler;
	int i, offset = 0;

	if (st->bIsFirstSlice) {
		AL_BitStreamLite_Init(&k.bs, data, ENC_HEADER_SIZE);
		write_config(ctx, &k, st, write_pps);
	}
	for (i = 0; i < st->iNumParts; i++)
		add_section(k.meta, part[i].uOffset, part[i].uSize, part[i].iUnk08, part[i].iUnk0c, 0);

	if (k.meta->uNumSection) {
		const AL_TStreamSection *last = &k.meta->pSections[k.meta->uNumSection - 1];

		offset = last->uOffset + last->uLength;
	}
	if (s->tChParam[0].bSubframeLatency)
		filler_mode = AL_FILLER_ENC;
	filler = filler_mode && st->iFiller;
	if (s->tChParam[0].bSubframeLatency)
		filler |= st->bIsLastSlice;
	if (filler) {
		AL_TBitStreamLite bs;
		int size;

		AL_BitStreamLite_Init(&bs, data, AL_Buffer_GetSize(stream));
		AL_BitStreamLite_SkipBits(&bs, offset * 8);
		size = write_filler(&k, &bs, st->iFiller, filler_mode == AL_FILLER_APP);
		if (size < st->iFiller)
			printf( "[WARNING] Filler data (%i) doesn't fit in the current buffer. Clip it to %i !\n",
			       st->iFiller, size);
		add_section(k.meta, offset, size, nuts->fdNut, -1,
			    filler_mode == AL_FILLER_APP ? AL_SECTION_APP_FILLER_FLAG
							 : AL_SECTION_FILLER_FLAG);
	}
	if (st->bIsLastSlice)
		add_section(k.meta, 0, 0, -1, -1, AL_SECTION_END_FRAME_FLAG);
	if (st->bIsIDR)
		for (i = 0; i < k.meta->uNumSection; i++)
			AL_StreamMetaData_SetSectionFlags(k.meta, i, k.meta->pSections[i].eFlags |
								     AL_SECTION_SYNC_FLAG);
}

/* ---- AVC ---- */
static AL_TNalHeader avc_header(uint8_t nut, uint8_t ref_idc, uint8_t layer, uint8_t temp_id)
{
	(void)layer;
	(void)temp_id;
	return (AL_TNalHeader){ { (ref_idc & 3) << 5 | (nut & 0x1f) }, 1 };
}

void AVC_GenerateSections(AL_TEncCtx *ctx, AL_TBuffer *stream, const AL_TEncPicStatus *st, bool write_pps)
{
	static const AL_TNuts nuts = { avc_header, 7, 8, 9, 12, 6, 6, ENC_T41 ? 23 : 15 };

	generate_sections(ctx, AL_GetAvcRbspWriter(), &nuts, stream, st, write_pps);
}

/* ---- HEVC ---- */
static AL_TNalHeader hevc_header(uint8_t nut, uint8_t ref_idc, uint8_t layer, uint8_t temp_id)
{
	(void)ref_idc;
	return (AL_TNalHeader){ { (nut & 0x3f) << 1 | (layer >> 5 & 1), layer << 3 | (temp_id + 1) }, 2 };
}

void HEVC_GenerateSections(AL_TEncCtx *ctx, AL_TBuffer *stream, const AL_TEncPicStatus *st, bool write_pps)
{
	static const AL_TNuts nuts = { hevc_header, 33, 34, 35, 38, 39, 32, 40 };

	generate_sections(ctx, AL_GetHevcRbspWriter(), &nuts, stream, st, write_pps);
}
