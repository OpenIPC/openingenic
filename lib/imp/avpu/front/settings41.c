// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* T41: settings of an encoder, defaults and checks; settings.c is the older generation.  Each
 * problem is named in out; the messages are those of the library. */
#include <stdarg.h>
#include "enc_front.h"

#if ENC_T41
#define PROFILE_CODEC_IDC	0xff0000ff
#define PROFILE_HEVC_RExt	0x01000004
#define PROFILE_CAVLC_444_INTRA	0x0000002c
#define PROFILE_JPEG		0x04000000
#define PROFILE_JPEG_EXT	0x04000001
#define PROFILE_JPEG_LOSSLESS	0x04000003
#define PROFILE_AVC_INTRA	0x00000800	/* constraint_set3 */

#define CORE_FREQUENCY		1200000000

__attribute__((format(printf, 3, 4)))
static int tell(void *out, const char *kind, const char *fmt, ...)
{
	va_list ap;

	if (out) {
		fprintf(out, "[%s]: ", kind);
		va_start(ap, fmt);
		vfprintf(out, fmt, ap);
		va_end(ap);
		fputs("\r\n", out);
	}
	return 1;
}
#define error(...) tell(out, "ERROR", __VA_ARGS__)
#define warning(...) tell(out, "WARNING", __VA_ARGS__)

static bool in_list(uint32_t v, const uint32_t *list, int n)
{
	while (n > 0)
		if (list[--n] == v)
			return true;
	return false;
}

static bool is_10bit_profile(uint32_t profile)
{
	static const uint32_t idc[] = { 0x6e, 0x7a, 0xf4, PROFILE_CAVLC_444_INTRA, 0x01000002, PROFILE_JPEG_LOSSLESS };

	return in_list(profile & PROFILE_CODEC_IDC, idc, ARRAY_LEN(idc)) ||
	       (profile & 0xff2000ff) == PROFILE_HEVC_RExt;
}

static bool is_12bit_profile(uint32_t profile)
{
	static const uint32_t idc[] = { 0xf4, PROFILE_CAVLC_444_INTRA, PROFILE_JPEG_EXT, PROFILE_JPEG_LOSSLESS };

	return in_list(profile & PROFILE_CODEC_IDC, idc, ARRAY_LEN(idc)) ||
	       (profile & 0xff6000ff) == PROFILE_HEVC_RExt;
}

static bool is_intra_profile(uint32_t profile)
{
	return (profile & PROFILE_CODEC_IDC) == PROFILE_CAVLC_444_INTRA ||
	       (AL_IS_AVC(profile) && (profile & PROFILE_AVC_INTRA)) || (profile & 0xff0200ff) == 0x01020004;
}

static int bit_depth(const AL_TEncChanParam *ch)
{
	return MAX(AL_GET_BITDEPTH_LUMA(ch->ePicFormat), AL_GET_BITDEPTH_CHROMA(ch->ePicFormat));
}

static bool has_auto_qp(const AL_TEncSettings *s)
{
	return s->eQpCtrlMode == AL_QP_CTRL_AUTO || s->eQpCtrlMode == AL_QP_CTRL_ADAPTIVE_AUTO;
}

/* ---- limits ---- */
/* bits per second and unit of the level tables; -1: profile without one */
uint32_t AL_sSettings_GetCpbVclFactor(uint32_t profile)
{
	static const struct { uint32_t profile; uint16_t factor; } factors[] = {
		{ 0x0000002c, 4000 }, { 0x00000042, 1000 }, { 0x0000004d, 1000 }, { 0x00000058, 1000 },
		{ 0x00000064, 1250 }, { 0x0000006e, 3000 }, { 0x0000007a, 4000 }, { 0x000000f4, 4000 },
		{ 0x000008f4, 4000 },
		{ 0x01000001, 1000 }, { 0x01000002, 1000 }, { 0x01000003, 1000 },
		{ 0x01020004, 4000 }, { 0x01030004, 4000 }, { 0x011c8004, 1333 },
		{ 0x01808004, 3000 }, { 0x01820004, 3000 }, { 0x01908004, 2000 },
		{ 0x01920004, 2000 }, { 0x01988004, 1500 }, { 0x019a0004, 1500 },
		{ 0x019c8004, 1000 }, { 0x01c08004, 2500 }, { 0x01c20004, 2500 },
		{ 0x01d08004, 1667 }, { 0x01d20004, 1667 }, { 0x01da0004, 1000 },
		{ 0x01e08004, 2000 }, { 0x01e20004, 2000 }, { 0x01e30004, 2000 },
		{ 0x01f08004, 1667 }, { 0x01f20004, 1667 }, { 0x01fa0004, 1000 },
		{ 0x01fc8004, 667 },
	};
	int i;

	for (i = 0; i < ARRAY_LEN(factors); i++)
		if (factors[i].profile == profile)
			return factors[i].factor;
	return -1;
}

uint32_t AL_sSettings_GetMaxCPBSize(const AL_TEncChanParam *ch)
{
	uint32_t factor = AL_sSettings_GetCpbVclFactor(ch->eProfile);

	if (AL_IS_AVC(ch->eProfile))
		return factor * AL_AVC_GetMaxCPBSize(ch->uLevel);
	if (AL_IS_HEVC(ch->eProfile))
		return factor * AL_HEVC_GetMaxCPBSize(ch->uLevel, ch->uTier);
	return 0;
}

static bool level_exists(uint32_t profile, int level)
{
	if (AL_IS_AVC(profile))
		return AL_AVC_CheckLevel(level);
	if (AL_IS_HEVC(profile))
		return AL_HEVC_CheckLevel(level);
	return AL_IS_JPEG(profile);
}

/* ---- defaults ---- */
void AL_Settings_SetDefaultRCParam(AL_TRCParam *rc)
{
	int i;

	rc->eRCMode = AL_RC_CONST_QP;
	rc->uInitialRemDelay = 135000;		/* 1.5 s */
	rc->uCPBSize = 270000;			/* 3 s */
	rc->uFrameRate = 30;
	rc->uClkRatio = 1000;
	rc->uTargetBitRate = 4000000;
	rc->uMaxBitRate = 4000000;
	rc->uMaxConsecSkip = UINT32_MAX;
	rc->iInitialQP = -1;
	for (i = 0; i < 3; i++) {
		rc->iMinQP[i] = -1;		/* the limits of the codec */
		rc->iMaxQP[i] = -1;
	}
	rc->uIPDelta = -1;
	rc->uPBDelta = -1;
	rc->bUseGoldenRef = true;
	rc->uPGoldenDelta = 2;
	rc->uGoldenRefFrequency = 10;
	rc->eOptions = 0;
	rc->uMinPSNR = 3300;
	rc->uMaxPSNR = 4200;
	rc->uMaxPelVal = 255;
}

void AL_Settings_SetDefaults(AL_TEncSettings *s)
{
	static const int32_t lda_factors[6] = { 51, 90, 151, 151, 151, 151 };
	static const int8_t temporal_dqp[4] = { 1, 2, 3, 4 };
	AL_TEncChanParam *ch;

	assert(s);
	Rtos_Memset(s, 0, sizeof(*s));
	ch = &s->tChParam[0];
	ch->eProfile = 0x01000001;		/* HEVC main */
	ch->uLevel = 51;
	ch->ePicFormat = 0x188;			/* 4:2:0, 8 bits */
	ch->uSrcBitDepth = 8;
	ch->eEncOptions = AL_OPT_RDO_COST_MODE;
	ch->eEncTools = AL_OPT_LF | AL_OPT_LF_X_SLICE | AL_OPT_LF_X_TILE | 0x200 | AL_OPT_SPATIAL_DIRECT;
	ch->iBetaOffset = -1;
	ch->iTcOffset = -1;
	ch->Direct8x8Infer = true;
	ch->uNumSlices = 1;
	ch->iQPTableDepth = 2;
	Rtos_Memset(ch->pMeRange, 0xff, sizeof(ch->pMeRange));
	ch->uMaxCuSize = 5;
	ch->uMinCuSize = 3;
	ch->uMaxTuSize = 5;
	ch->uMinTuSize = 2;
	ch->uMaxTransfoDepthIntra = 1;
	ch->uMaxTransfoDepthInter = 1;
	ch->StrongIntraSmooth = true;
	ch->eEntropyMode = AL_MODE_CABAC;
	ch->X_Density = 1;
	ch->Y_Density = 1;
	ch->uSRDThreshold = 15;
	ch->MaxNumMergeCand = 5;
	ch->eLdaCtrlMode = AL_AUTO_LDA;
	Rtos_Memcpy(ch->LdaFactors, lda_factors, sizeof(lda_factors));
	ch->tGopParam.eMode = AL_GOP_MODE_DEFAULT;
	ch->tGopParam.uGopLength = 30;
	ch->tGopParam.uFreqIDR = UINT32_MAX;
	ch->tGopParam.uFreqRP = UINT32_MAX;
	ch->tGopParam.bWriteAvcHdrSvcExt = true;
	Rtos_Memcpy(ch->tGopParam.tempDQP, temporal_dqp, sizeof(temporal_dqp));
	AL_Settings_SetDefaultRCParam(&ch->tRCParam);

	s->eColourDescription = 1;		/* reserved */
	s->eTransferCharacteristics = 2;	/* unspecified, as the next */
	s->eColourMatrixCoeffs = 2;
	s->eScalingList = AL_SCL_BY_CODEC;
	s->bForceLoad = true;
	s->NumView = 1;
	s->NumLayer = 1;
}

/* what follows from the profile */
void AL_Settings_SetDefaultParam(AL_TEncSettings *s)
{
	AL_TEncChanParam *ch = &s->tChParam[0];
	AL_TRCParam *rc = &ch->tRCParam;
	uint32_t codec = AL_GET_CODEC(ch->eProfile);
	int min, max, i;

	if (ch->eEncOptions & AL_OPT_SRD)
		rc->eOptions |= AL_RC_OPT_STATIC_SCENE;
	AL_ParamConstraints_GetQPBounds(codec, &min, &max);
	for (i = 0; i < 3; i++) {
		if (rc->iMinQP[i] == -1)
			rc->iMinQP[i] = min;
		if (rc->iMaxQP[i] == -1)
			rc->iMaxQP[i] = max;
	}
	if (codec == AL_CODEC_AVC || codec == AL_CODEC_JPEG)
		ch->uMaxCuSize = 4;
	if (s->eScalingList == AL_SCL_BY_CODEC && (codec == AL_CODEC_AVC || codec == AL_CODEC_HEVC))
		s->eScalingList = codec == AL_CODEC_AVC ? AL_SCL_FLAT : AL_SCL_DEFAULT;
}

/* ---- validity: nothing is changed ---- */
static bool profile_exists(uint32_t profile)
{
	static const uint32_t profiles[] = {
		0x0000002c, 0x00000042, 0x00000242, 0x0000004d, 0x00000064, 0x00001064, 0x00003064,
		0x0000006e, 0x0000086e, 0x0000007a, 0x0000087a, 0x000000f4, 0x000008f4,
		0x01000001, 0x01000002, 0x01000003,
		0x01808004, 0x01908004, 0x01988004, 0x01c08004, 0x01c20004,
		0x01d08004, 0x01d20004, 0x01da0004, 0x01dc8004,
		0x01e08004, 0x01e20004, 0x01e30004,
		0x01f08004, 0x01f20004, 0x01fa0004, 0x01fc8004,
		PROFILE_JPEG, PROFILE_JPEG_EXT, PROFILE_JPEG_LOSSLESS,
	};

	return in_list(profile, profiles, ARRAY_LEN(profiles));
}

static int check_format(const AL_TEncChanParam *ch, void *out)
{
	uint32_t profile = ch->eProfile;
	int chroma = AL_GET_CHROMA_MODE(ch->ePicFormat), depth = bit_depth(ch), err = 0;

	if (!profile_exists(profile))
		err += error("Invalid parameter: Profile");
	if (is_10bit_profile(profile) && depth > 8)
		err += error("The hardware IP doesn't support 10-bit encoding");
	if (is_12bit_profile(profile) && depth > 10)
		err += error("The hardware IP doesn't support 12-bit encoding");
	if (chroma > (AL_IS_JPEG(profile) ? AL_CHROMA_4_2_2 : AL_CHROMA_4_2_0))
		err += error("The specified ChromaMode is not supported by the IP");
	if (ch->uSrcWidth != ch->uEncWidth || ch->uSrcHeight != ch->uEncHeight)
		err += error("Different input and output resolutions are not supported by the IP");
	if (!level_exists(profile, ch->uLevel))
		err += error("Invalid parameter: Level");
	if (is_intra_profile(profile) && (ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL))
		err += error("Pyramidal and IntraProfile is not supported");
	return err;
}

static int check_blocks(const AL_TEncSettings *s, const AL_TEncChanParam *ch, void *out)
{
	uint32_t codec = AL_GET_CODEC(ch->eProfile);
	int cabac = s->tChParam[0].uCabacInitIdc, err = 0;
	AL_NumCoreDiagnostic diag;

	if (ch->uMinCuSize != 3)
		err += error("Invalid parameter: MinCuSize");
	if ((codec == AL_CODEC_HEVC && ch->uMaxCuSize != 5) ||
	    ((codec == AL_CODEC_AVC || codec == AL_CODEC_JPEG) && ch->uMaxCuSize != 4))
		err += error("Invalid parameter: Log2MaxCuSize");
	if (ch->uNumCore) {
		if (!AL_Constraint_NumCoreIsSane(codec, ch->uEncWidth, ch->uNumCore, ch->uMaxCuSize, &diag))
			err += error("Invalid parameter: NumCore. The width should at least be %d CTB per core. With the specified number of core, it is %d CTB per core. (Multi core alignement constraint might be the reason of this error if the CTB are equal)",
				     diag.requiredWidthInCtbPerCore, diag.actualWidthInCtbPerCore);
		if (codec == AL_CODEC_HEVC && cabac > 1)
			err += error("Invalid parameter: CabacInit");
		if (codec == AL_CODEC_HEVC && ch->uEncWidth < ch->uNumCore * 256)
			err += error("Invalid parameter: NumCore. The width should at least be 256 pixels per core for HEVC conformance");
	}
	if (codec == AL_CODEC_AVC && cabac > 2)
		err += error("Invalid parameter: CabacInit");
	if (ch->uEncHeight <= 1 << ch->uMaxCuSize)
		err += error("Invalid parameter: Height. The encoded height should at least be 2 CTB");
	if (ch->eEncTools & AL_OPT_WPP)
		err += error("Wavefront encoding not supported by the IP");
	return err;
}

static int check_rate(const AL_TEncChanParam *ch, void *out)
{
	const AL_TRCParam *rc = &ch->tRCParam;
	uint32_t codec = AL_GET_CODEC(ch->eProfile);
	int min, max, i, err = 0;

	AL_ParamConstraints_GetQPBounds(codec, &min, &max);
	for (i = 0; i < 3; i++) {
		if (rc->iMaxQP[i] < rc->iMinQP[i])
			err += error("Invalid parameters: MinQP and MaxQP");
		if (rc->iMaxQP[i] > max)
			err += error("Invalid parameter: MaxQP");
		if (rc->iMinQP[i] < min)
			err += error("Invalid parameter: MinQP");
	}
	if (rc->iInitialQP > max)
		err += error("Invalid parameter: SliceQP");
	if ((rc->eRCMode == AL_RC_CBR || rc->eRCMode == AL_RC_VBR) && rc->uTargetBitRate < 10)
		err += error("Invalid parameter: BitRate");
	if (codec == AL_CODEC_JPEG && rc->eRCMode != AL_RC_CBR && rc->eRCMode != AL_RC_CONST_QP)
		err += error("Invalid bitrate mode for JPEG");
	return err;
}

static int check_gop(const AL_TEncChanParam *ch, void *out)
{
	const AL_TGopParam *gop = &ch->tGopParam;
	int err = 0, ctb = 1 << ch->uMaxCuSize;

	if (ch->tRCParam.eRCMode == AL_RC_LOW_LATENCY && gop->uNumB)
		err += error("B Picture not allowed in LOW_LATENCY Mode");
	if (ch->bSubframeLatency && gop->uNumB)
		err += error("B Picture not allowed in subframe latency");
	if (gop->eMode & AL_GOP_MODE_DEFAULT) {
		if (gop->uGopLength > 1000)
			err += error("Invalid parameter: Gop.Length");
		if (gop->uNumB > 4)
			err += error("Invalid parameter: Gop.NumB");
	}
	if (!ch->uNumSlices || ch->uNumSlices > (ch->uEncHeight + ctb - 1) / ctb ||
	    ch->uNumSlices > AL_MAX_ENC_SLICE || (ch->bSubframeLatency && ch->uNumSlices > 32))
		err += error("Invalid parameter: NumSlices");
	return err;
}

static int check_picture(const AL_TEncSettings *s, const AL_TEncChanParam *ch, void *out)
{
	int err = 0, numb = ch->tGopParam.uNumB;

	if (ch->eEncOptions & AL_OPT_FORCE_MV_CLIP) {
		if (s->uClipHrzRange < 64 || s->uClipHrzRange > ch->uEncWidth)
			err += error("Horizontal clipping range must be between 64 and Picture width! ");
		if (s->uClipVrtRange < 8 || s->uClipVrtRange > ch->uEncHeight)
			err += error("Vertical clipping range must be between 8 and Picture Height! ");
	}
	switch (AL_ParamConstraints_CheckResolution(ch->eProfile, AL_GET_CHROMA_MODE(ch->ePicFormat),
						    1 << ch->uMaxCuSize, ch->uEncWidth, ch->uEncHeight)) {
	case 1:
	case 2:
		err += error("Width shall be multiple of 2 on 420 or 422 chroma mode!");
		break;
	case 3:
		err += error("LCU64x64 encoding is currently limited to resolution higher or equal to 72x72!");
		break;
	}
	if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && numb != 3 && numb != 5 && numb != 7 && numb != 15)
		err += error("PYRAMIDAL GOP pattern only allows 3, 5, 7, 15 B Frames");
	return err;
}

static int check_qp(const AL_TEncSettings *s, const AL_TEncChanParam *ch, void *out)
{
	int err = 0, qp = ch->tRCParam.iInitialQP;

	if (!AL_ParamConstraints_CheckChromaOffsets(ch->eProfile, ch->iCbPicQpOffset, ch->iCrPicQpOffset,
						    ch->iCbSliceQpOffset, ch->iCrSliceQpOffset))
		err += error("Invalid chroma QP offset. Check following parameters: CrQpOffset/CbQpOffset/SliceCbQpOffset/SliceCrQpOffset");
	if (!AL_IS_AVC(ch->eProfile))
		return err;
	if (qp >= 0 && s->eQpCtrlMode == AL_QP_CTRL_NONE && s->eQpTableMode == AL_QP_TABLE_NONE) {
		if ((unsigned)(qp + ch->iCrSliceQpOffset) > 51)
			err += error("Invalid parameter: SliceQP, CrQpOffset");
		if ((unsigned)(qp + ch->iCbSliceQpOffset) > 51)
			err += error("Invalid parameter: SliceQP, CbQpOffset");
	}
	if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && AL_GET_PROFILE_IDC(ch->eProfile) == 0x42)
		err += error("PYRAMIDAL GOP pattern doesn't allows baseline profile");
	return err;
}

/* a ring holds only the previous picture */
static int check_ring(const AL_TEncChanParam *ch, void *out)
{
	const AL_TGopParam *gop = &ch->tGopParam;
	const char *what = NULL;
	int err = 0;

	if (!(ch->eEncOptions & AL_OPT_MMA))
		return 0;
	if (gop->bEnableLT || gop->uFreqLT)
		what = "Long Term Reference";
	else if (gop->bLTRC)
		what = "LTRC";
	else if (gop->uNumB)
		what = "B-Frame";
	if (what)
		err += error("Invalid Parameter: MMA cannot be use with %s", what);
	if (ch->eEncOptions & AL_OPT_FORCE_REC)
		err += error("Reconstructed Output is not available in MMA mode");
	return err;
}

int AL_Settings_CheckValidity(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	int err = check_format(ch, out);

	err += check_blocks(s, ch, out);
	err += check_rate(ch, out);
	err += check_gop(ch, out);
	err += check_picture(s, ch, out);
	err += check_qp(s, ch, out);
	if (ch->eVideoMode != AL_VM_PROGRESSIVE)
		err += error("Invalid parameter: VideoMode");
	err += check_ring(ch, out);
	if (s->bDependentSlice && !AL_IS_HEVC(ch->eProfile))
		err += error("The parameter DependentSlice is only available for HEVC");
	if (ch->bSubframeLatency && AL_IS_AVC(ch->eProfile) && ch->uEncHeight >> ch->uMaxCuSize < ch->uNumCore)
		err += error("In SliceLat and with AVC, the encoding height must be equal to (CTB size) * (numCore)");
	return err;
}

/* ---- coherency: what does not fit together is adjusted ---- */
static bool fits_depth(int depth, uint32_t profile)
{
	return depth == 8 || (depth == 10 && is_10bit_profile(profile)) || (depth == 12 && is_12bit_profile(profile));
}

static bool fits_chroma(int chroma, uint32_t profile)
{
	uint32_t idc = profile & PROFILE_CODEC_IDC;
	bool rext = idc == PROFILE_HEVC_RExt, all = idc == 0xf4 || idc == PROFILE_CAVLC_444_INTRA;

	switch (chroma) {
	case AL_CHROMA_4_0_0:
		return all || idc == 0x64 || idc == 0x6e || idc == 0x7a || rext || AL_IS_JPEG(profile);
	case AL_CHROMA_4_2_0:
		return (profile & 0xff0400ff) != 0x01040004;
	case AL_CHROMA_4_2_2:
		return all || idc == 0x7a || (rext && !(profile & 0xc0000)) || AL_IS_JPEG(profile);
	case AL_CHROMA_4_4_4:
		return all || (rext && !(profile & 0x1c0000));
	}
	return false;
}

bool checkProfileCoherency(int depth, int chroma, uint32_t profile)
{
	return fits_depth(depth, profile) && fits_chroma(chroma, profile);
}

static uint32_t minimum_profile(uint32_t codec, int depth, int chroma)
{
	/* by chroma format; 8, 10, 12 bits; 0: there is none */
	static const uint32_t avc[3][4] = {
		{ 0x64, 0x242, 0x7a, 0xf4 }, { 0x6e, 0x6e, 0x7a, 0xf4 }, { 0xf4, 0xf4, 0xf4, 0xf4 },
	};
	static const uint32_t hevc[3][4] = {
		{ 0x01fc8004, 0x01000001, 0x01f08004, 0x01e08004 },
		{ 0x01dc8004, 0x01000002, 0x01d08004, 0x01c08004 },
		{ 0, 0x01988004, 0x01908004, 0x01808004 },
	};
	uint32_t profile = 0;
	int d = (depth - 8) / 2;

	assert(depth == 8 || depth == 10 || depth == 12);
	assert(chroma <= AL_CHROMA_4_4_4);
	switch (codec) {
	case AL_CODEC_AVC: return avc[d][chroma];
	case AL_CODEC_HEVC: profile = hevc[d][chroma]; break;
	case AL_CODEC_JPEG: profile = depth == 8 ? PROFILE_JPEG : depth == 12 ? PROFILE_JPEG_EXT : 0; break;
	}
	assert(profile);
	return profile;
}

/* not counted */
static void adjust_refresh(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	AL_TGopParam *gop = &ch->tGopParam;
	int lcus;

	if (gop->eGdrMode != AL_GDR_OFF) {
		if (!AL_IS_JPEG(ch->eProfile) && !(s->uEnableSEI & AL_SEI_RP)) {
			s->uEnableSEI |= AL_SEI_RP;
			warning("Force Recovery Point SEI in GDR");
		}
		if (ch->eEncTools & AL_OPT_LF) {
			ch->eEncTools &= ~AL_OPT_LF;
			warning("Loop filter is not allowed with GDR enabled");
		}
		lcus = round_up(gop->eGdrMode == AL_GDR_VERTICAL ? ch->uEncWidth : ch->uEncHeight,
				1 << ch->uMaxCuSize) >> ch->uMaxCuSize;
		if ((int)gop->uFreqRP < lcus) {
			gop->uFreqRP = lcus;
			warning("Frequency of recovery point must be at least equal to the number of LCU line/column");
		}
	}
	if (!(ch->eEncTools & AL_OPT_LF)) {
		ch->iBetaOffset = 0;
		ch->iTcOffset = 0;
	}
}

static int adjust_jpeg(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	AL_TGopParam *gop = &s->tChParam[0].tGopParam;
	int num = 0;

	if (s->eAspectRatio == 2 || s->eAspectRatio == 3)
		warning("Ignoring frame aspect ratio (AspectRatio) in JPEG. JPEG only allows pixel ratio parameters (AspectRatioUnit/X_Density/Y_Density)");
	s->eAspectRatio = 4;
	if (gop->eMode != AL_GOP_MODE_DEFAULT || gop->uGopLength != 1 || gop->uNumB) {
		gop->eMode = AL_GOP_MODE_DEFAULT;
		gop->uGopLength = 1;
		gop->uNumB = 0;
		num++;
	}
	s->eQpCtrlMode = AL_QP_CTRL_NONE;
	s->eQpTableMode = AL_QP_TABLE_NONE;
	if (ch->LossLess) {
		warning("LossLess param is deprecated. Switch profile to JPEG_LOSSLESS");
		ch->eProfile = PROFILE_JPEG_LOSSLESS;
	}
	if (ch->eEncOptions & AL_OPT_FORCE_REC) {
		warning("Reconstructed Output is not available for JPEG");
		ch->eEncOptions &= ~AL_OPT_FORCE_REC;
	}
	return num;
}

static int adjust_cu_qp_depth(const AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	int num = 0;

	if (!has_auto_qp(s) && s->eQpTableMode != AL_QP_TABLE_RELATIVE && s->eQpTableMode != AL_QP_TABLE_ABSOLUTE) {
		ch->uCuQPDeltaDepth = 0;
		return 0;
	}
	if (ch->uMaxCuSize - ch->uCuQPDeltaDepth < ch->uMinCuSize) {
		num += warning("CuQpDeltaDepth doesn't match Log2MinCUSize");
		ch->uCuQPDeltaDepth = ch->uMaxCuSize - ch->uMinCuSize;
	}
	if (has_auto_qp(s) && ch->uMaxCuSize == 6 && !ch->uCuQPDeltaDepth) {
		num += warning("CuQPDeltaDepth shall be superior to zero in AUTO_QP mode!");
		ch->uCuQPDeltaDepth = 1;
	}
	return num;
}

static int adjust_bit_rate(AL_TEncChanParam *ch, TFourCC fourcc, void *out)
{
	AL_TRCParam *rc = &ch->tRCParam;
	AL_TDimension dim = { ch->uEncWidth, ch->uEncHeight };
	int num = 0, first = AL_IS_JPEG(ch->eProfile) ? 1 : 0;
	uint64_t rate;

	if (rc->eRCMode == AL_RC_CBR) {
		rc->uMaxBitRate = rc->uTargetBitRate;
	} else if (rc->uMaxBitRate < rc->uTargetBitRate) {
		num += warning("The specified MaxBitRate has to be greater than or equal to [Target]BitRate and will be adjusted");
		rc->uMaxBitRate = rc->uTargetBitRate;
	}
	if (rc->eRCMode == AL_RC_CBR && !AL_IS_JPEG(ch->eProfile)) {
		/* not more than uncompressed */
		rate = (uint64_t)((uint32_t)GetPcmVclNalSize(dim, AL_GetChromaMode(fourcc), bit_depth(ch))) * 8 *
		       rc->uFrameRate;
		if (rate < rc->uTargetBitRate) {
			num += warning("The specified TargetBitRate is too high for this use case and will be adjusted");
			rc->uTargetBitRate = rate;
			rc->uMaxBitRate = rate;
		}
	}
	if (ch->tGopParam.uNumB && (rc->uPBDelta >= first) != (rc->uIPDelta >= first)) {
		warning("Both or none of PBDelta and IPDelta parameters must be set at the same time. They will be adjusted.");
		rc->uPBDelta = -1;
		rc->uIPDelta = -1;
	}
	return num;
}

/* negative: as far as possible */
static int limit_range(int16_t *range, int min, int max, const char *name, void *out)
{
	if (*range < 0 || (*range >= min && *range <= max))
		return 0;
	*range = MIN(MAX(*range, min), max);
	return warning("Range of %s is [%d; %d]", name, min, max);
}

static int adjust_ranges(AL_TEncChanParam *ch, void *out)
{
	bool avc = AL_IS_AVC(ch->eProfile);
	int min_vrt = avc ? 8 : 16, max = avc ? 24 : 32, num;

	num = limit_range(&ch->pMeRange[1][0], 0, max, "Hrz P-frame Me-range", out);
	num += limit_range(&ch->pMeRange[1][1], min_vrt, max, "Vrt P-frame Me-range", out);
	num += limit_range(&ch->pMeRange[0][0], 0, 16, "Hrz B-frame Me-range", out);
	num += limit_range(&ch->pMeRange[0][1], min_vrt, min_vrt, "Vrt B-frame Me-range", out);
	return num;
}

static int adjust_ring(AL_TEncChanParam *ch, void *out)
{
	int min = AL_IS_AVC(ch->eProfile) ? 8 : 16;

	if (!(ch->eEncOptions & AL_OPT_MMA))
		return 0;
	if (ch->uMVVRange < min) {
		ch->uMVVRange = min;
		return warning("MVVRange is too low; it will be adjusted");
	}
	if (ch->uMVVRange % 8) {
		ch->uMVVRange = round_up(ch->uMVVRange, 8);
		return warning("MVVRange shall be multiple of 8; it will be adjusted");
	}
	return 0;
}

static int adjust_intra(AL_TGopParam *gop, void *out)
{
	int num = 0;

	if (gop->uGopLength > 1) {
		gop->uGopLength = 0;
		num += warning("Gop.Length shall be set to 0 or 1 for Intra only profile; it will be adjusted");
	}
	if (gop->uFreqIDR > 1) {
		gop->uFreqIDR = 0;
		num += warning("Gop.uFreqIDR shall be set to 0 or 1 for Intra only profile; it will be adjusted");
	}
	return num;
}

static int adjust_avc(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	uint32_t profile = ch->eProfile;
	int num = 0;

	ch->uMaxTuSize = 3;
	ch->iCbSliceQpOffset = 0;
	ch->iCrSliceQpOffset = 0;
	ch->eEncTools &= ~AL_OPT_WPP;
	if (profile != PROFILE_CAVLC_444_INTRA && AL_GET_PROFILE_IDC(profile) < 100) {
		ch->uMaxTuSize = 2;
		if (ch->iCrPicQpOffset != ch->iCbPicQpOffset) {
			ch->iCrPicQpOffset = ch->iCbPicQpOffset;
			num += warning("The Specified CrQpOffset is not allowed; it will be adjusted");
		}
		if (s->eScalingList != AL_SCL_FLAT) {
			s->eScalingList = AL_SCL_FLAT;
			num += warning("The specified ScalingList is not allowed; it will be adjusted");
		}
		if (AL_GET_CHROMA_MODE(ch->ePicFormat) != AL_CHROMA_4_2_0) {
			ch->ePicFormat = (ch->ePicFormat & 0xf0ff) | AL_CHROMA_4_2_0 << 8;
			num += warning("The specified ChromaMode and Profile are not allowed; they will be adjusted");
		}
	}
	if ((profile == PROFILE_CAVLC_444_INTRA || AL_GET_PROFILE_IDC(profile) == 0x42) &&
	    ch->eEntropyMode == AL_MODE_CABAC) {
		ch->eEntropyMode = AL_MODE_CAVLC;
		num += warning("CABAC encoding is not allowed with this profile; CAVLC will be used instead");
	}
	if ((profile == 0x42 || profile == 0x242 || profile == 0x3064) && ch->tGopParam.uNumB) {
		ch->tGopParam.uNumB = 0;
		num += warning("The specified NumB is not allowed in this profile; it will be adjusted");
	}
	if (ch->uCuQPDeltaDepth) {
		num += warning("In AVC CuQPDeltaDepth is not allowed; it will be adjusted");
		ch->uCuQPDeltaDepth = 0;
	}
	return num;
}

static int adjust_gop(AL_TEncChanParam *ch, void *out)
{
	AL_TGopParam *gop = &ch->tGopParam;
	int num = 0, group;

	if (ch->bForcePpsIdToZero && !(gop->eMode & AL_GOP_FLAG_LOW_DELAY) && gop->uNumB) {
		ch->bForcePpsIdToZero = false;
		num += warning("ForcePpsIdToZero can't be used with the reordered B-Frames. It will be disabled");
	}
	if (gop->uNumB || ch->tRCParam.eRCMode != AL_RC_CONST_QP)
		ch->tRCParam.bUseGoldenRef = false;
	if (gop->eMode == AL_GOP_MODE_LOW_DELAY_B && (gop->uGopLength < 1 || gop->uGopLength > 4)) {
		gop->uGopLength = gop->uGopLength > 4 ? 4 : 1;
		num += warning("The specified Gop.Length value in low delay B mode is not allowed, value will be adjusted");
	}
	group = gop->uNumB + 1;
	if ((gop->eMode & AL_GOP_MODE_PYRAMIDAL) && gop->uGopLength % group) {
		gop->uGopLength = round_up(gop->uGopLength, group);
		num += warning("The specified Gop.Length value in pyramidal gop mode is not reachable, value will be adjusted");
	}
	return num;
}

/* the automatic QP control moves the QP by 3 */
static bool fits_auto_qp(int qp)
{
	return qp >= 3 && qp <= 48;
}

static int adjust_qp_offsets(const AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	int num = 0, qp = ch->tRCParam.iInitialQP;

	/* AVC has no offsets of the slice any more */
	if (!has_auto_qp(s) || qp < 0 || AL_IS_JPEG(ch->eProfile))
		return 0;
	if (!fits_auto_qp(qp + ch->iCrPicQpOffset + ch->iCrSliceQpOffset)) {
		ch->iCrSliceQpOffset = 0;
		ch->iCrPicQpOffset = 0;
		num += warning("With this QPControlMode, this CrQPOffset cannot be set for this SliceQP");
	}
	if (!fits_auto_qp(qp + ch->iCbPicQpOffset + ch->iCbSliceQpOffset)) {
		ch->iCbSliceQpOffset = 0;
		ch->iCbPicQpOffset = 0;
		num += warning("With this QPControlMode, this CbQPOffset cannot be set for this SliceQP");
	}
	return num;
}

static int adjust_long_term(AL_TGopParam *gop0, AL_TGopParam *gop, void *out)
{
	int num = 0;

	/* these two are not counted */
	if (gop0->bLTRC && gop0->eMode != AL_GOP_MODE_DEFAULT && gop0->eMode != AL_GOP_MODE_LOW_DELAY_P) {
		gop0->bLTRC = false;
		warning("LTRC is not allowed in this configuration, it is disabled");
	}
	if (gop0->bLTRC && !gop0->bEnableLT) {
		gop0->bEnableLT = true;
		warning("Enabling long term as Long Term Reference Candidate (LTRC) is enabled");
	}
	if (gop->uFreqLT && !gop->bEnableLT) {
		gop->bEnableLT = true;
		num += warning("Enabling long term references as a long term frequency is provided");
	}
	if (gop->bEnableLT && !gop->uFreqLT) {
		gop->uFreqLT = gop->uGopLength;
		num += warning("Setting long term frequency to gop length as long term is enabled");
	}
	if ((gop->eMode & AL_GOP_MODE_PYRAMIDAL) && gop->bEnableLT) {
		gop->bEnableLT = false;
		gop->uFreqLT = 0;
		num += warning("Long Term reference are not allowed with PYRAMIDAL GOP, it will be adjusted");
	}
	return num;
}

/* 0xff: no level is enough */
static uint8_t minimum_level(const AL_TEncChanParam *ch)
{
	const AL_TRCParam *rc = &ch->tRCParam;
	uint32_t unit = AL_sSettings_GetCpbVclFactor(ch->eProfile);
	int dpb = AL_DPBConstraint_GetMaxDPBSize(ch), size;
	uint8_t level;

	if (AL_IS_AVC(ch->eProfile)) {
		size = ((ch->uEncWidth + 15) >> 4) * ((ch->uEncHeight + 15) >> 4);
		level = AL_AVC_GetLevelFromFrameSize(size);
		level = MAX(level, AL_AVC_GetLevelFromMBRate(rc->uFrameRate * size));
		level = MAX(level, AL_AVC_GetLevelFromBitrate((rc->uMaxBitRate + unit - 1) / unit));
		return MAX(level, AL_AVC_GetLevelFromDPBSize(dpb * size));
	}
	/* bit rates count double without the lower_bit_rate flag */
	if ((ch->eProfile & PROFILE_CODEC_IDC) == PROFILE_HEVC_RExt && (ch->eProfile & 0xff0080ff) != 0x01008004)
		unit *= 2;
	size = ch->uEncWidth * ch->uEncHeight;
	level = AL_HEVC_GetLevelFromFrameSize(size);
	level = MAX(level, AL_HEVC_GetLevelFromPixRate(rc->uFrameRate * size));
	level = MAX(level, AL_HEVC_GetLevelFromBitrate((rc->uMaxBitRate + unit - 1) / unit, ch->uTier));
	level = MAX(level, AL_HEVC_GetLevelFromDPBSize(dpb, rc->uFrameRate * size));
	return MAX(level, AL_HEVC_GetLevelFromTileCols(ch->uNumCore));
}

/* number of adjustments; -1: no level is high enough */
static int adjust_level(AL_TEncChanParam *ch, void *out)
{
	static const char too_high[] = "The specified configuration requires a level too high for the IP encoder";
	AL_TRCParam *rc = &ch->tRCParam;
	uint8_t level = minimum_level(ch);
	uint32_t max;
	int num = 0;

	if (level == 0xff) {
		error("%s", too_high);
		return -1;
	}
	if (ch->uLevel < level) {
		num += warning("%s", level_exists(ch->eProfile, level) ?
			       "The specified Level is too low and will be adjusted" : too_high);
		ch->uLevel = level;
	}
	if (AL_IS_HEVC(ch->eProfile) && ch->uLevel < 40)
		ch->uTier = 0;
	if (rc->eRCMode != AL_RC_CONST_QP) {
		max = AL_sSettings_GetMaxCPBSize(ch);
		if ((uint64_t)rc->uCPBSize * rc->uMaxBitRate / 90000 > max) {
			num += warning("The specified CPBSize is higher than the Max CPBSize allowed for this level and will be adjusted");
			rc->uCPBSize = max * 90000ull / rc->uMaxBitRate;
		}
	}
	return num;
}

/* the cores work on columns of tiles; the slices of all are at the same height */
static int adjust_slices_to_tiles(AL_TEncChanParam *ch, void *out)
{
	static const int cycles[4] = { 1919, 1919, -1, -1 };
	AL_CoreConstraint c;
	int cores = ch->uNumCore, max = AL_HEVC_GetMaxTileRows(ch->uLevel);

	AL_CoreConstraint_Init(&c, CORE_FREQUENCY, 6, cycles, 0, 4096, 1);
	if (!cores)
		cores = AL_CoreConstraint_GetExpectedNumberOfCores(&c, ch->uEncWidth, ch->uEncHeight,
								   AL_GET_CHROMA_MODE(ch->ePicFormat),
								   ch->tRCParam.uFrameRate * 1000,
								   ch->tRCParam.uClkRatio);
	if (cores < 2 || ch->uNumSlices <= max)
		return 0;
	ch->uNumSlices = max;
	return warning("With this Configuration, this NumSlices cannot be set");
}

/* a type without a limit takes over that of another one */
static void complete_max_sizes(uint32_t *size)
{
	if (!size[AL_SLICE_P])
		size[AL_SLICE_P] = size[AL_SLICE_I];
	if (!size[AL_SLICE_B])
		size[AL_SLICE_B] = size[AL_SLICE_P];
	if (!size[AL_SLICE_P])
		size[AL_SLICE_P] = size[AL_SLICE_B];
	if (!size[AL_SLICE_I])
		size[AL_SLICE_I] = size[AL_SLICE_P];
}

int AL_Settings_CheckCoherency(AL_TEncSettings *s, AL_TEncChanParam *ch, TFourCC fourcc, void *out)
{
	AL_TEncChanParam *ch0;
	AL_TGopParam *gop = &ch->tGopParam;
	AL_TRCParam *rc = &ch->tRCParam;
	int num, res, max_b, depth = bit_depth(ch);

	assert(s);
	ch0 = &s->tChParam[0];
	num = AL_GetBitDepth(fourcc) < depth;
	max_b = MAX(gop->uGopLength - 2, 0);
	if (gop->eMode == AL_GOP_MODE_DEFAULT && gop->uNumB > max_b) {
		warning("Number of B frames per GOP is too high");
		gop->uNumB = max_b;
	}
	if (ch->bUseUniformSliceType && !AL_IS_AVC(ch->eProfile)) {
		warning("Use uniform slice type is not available in this codec");
		ch->bUseUniformSliceType = false;
	}
	if (ch->uSliceSize && ch->uMaxCuSize > 5) {
		num += warning("Slice size is not available with Log2MaxCuSize > 5");
		ch->uSliceSize = 0;
	}
	adjust_refresh(s, ch, out);
	if (AL_IS_JPEG(ch->eProfile))
		num += adjust_jpeg(s, ch, out);
	if (!checkProfileCoherency(depth, AL_GET_CHROMA_MODE(ch->ePicFormat), ch0->eProfile)) {
		num += warning("Adapting profile to support bitdepth and chroma mode");
		ch0->eProfile = minimum_profile(AL_GET_CODEC(ch0->eProfile), depth, AL_GET_CHROMA_MODE(ch->ePicFormat));
	}
	num += adjust_cu_qp_depth(s, ch, out);
	num += adjust_bit_rate(ch, fourcc, out);
	num += adjust_ranges(ch, out);
	if (ch->uSliceSize && (ch->eEncTools & AL_OPT_WPP)) {
		ch->eEncTools &= ~AL_OPT_WPP;
		num += warning("Wavefront Parallel Processing is not allowed with SliceSize; it will be adjusted");
	}
	if (is_intra_profile(ch->eProfile))
		num += adjust_intra(gop, out);
	num += adjust_ring(ch, out);
	if (AL_IS_AVC(ch->eProfile))
		num += adjust_avc(s, ch, out);
	num += adjust_gop(ch, out);
	num += adjust_qp_offsets(s, ch, out);
	num += adjust_long_term(&ch0->tGopParam, gop, out);
	if ((gop->eMode & AL_GOP_MODE_PYRAMIDAL) && AL_IS_AVC(ch->eProfile) &&
	    !(ch->eEncTools & AL_OPT_SPATIAL_DIRECT)) {
		ch->eEncTools |= AL_OPT_SPATIAL_DIRECT;
		num += warning("AVC Pyramidal GOP requires direct spatial bi-prediction, it will be adjusted");
	}
	if (!AL_IS_JPEG(ch->eProfile)) {
		res = adjust_level(ch, out);
		if (res < 0)
			return -1;
		num += res;
	}
	if (rc->uCPBSize < rc->uInitialRemDelay) {
		num += warning("The specified InitialDelay is bigger than CPBSize and will be adjusted");
		rc->uInitialRemDelay = rc->uCPBSize;
	}
	if (AL_IS_HEVC(ch->eProfile))
		num += adjust_slices_to_tiles(ch, out);

	/* from here on nothing is counted */
	if (gop->eGdrMode == AL_GDR_VERTICAL)
		ch->eEncTools |= AL_OPT_CONST_INTRA_PRED;
	if (rc->eRCMode == AL_RC_CONST_QP && rc->iInitialQP < 0)
		rc->iInitialQP = 30;
	if (ch->eEncOptions & AL_OPT_SRD) {
		if (ch->uSRDThreshold == 0 || ch->uSRDThreshold == 255) {
			warning("SRD threshold range is [1:254], value will be adjusted");
			ch->uSRDThreshold = ch->uSRDThreshold ? 254 : 1;
		}
		if (rc->eOptions & AL_RC_OPT_SC_PREVENTION) {
			warning("SRD and Scene change prevention can't be activated at the same time. Scene change prevention will be deactivated !!!");
			rc->eOptions &= ~AL_RC_OPT_SC_PREVENTION;
		}
	}
	complete_max_sizes(rc->pMaxPictureSize);
	return num;
}
#endif
