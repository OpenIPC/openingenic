// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* T31, T40: settings of an encoder, defaults and checks.  Each problem is counted and named in out; the
 * messages are those of the library. */
#include <string.h>
#include "enc_front.h"

#if !ENC_T41
#define PROFILE_CODEC_IDC	0xff0000ff
#define PROFILE_HEVC_RExt	0x01000004
#define PROFILE_AVC_INTRA	0x00000800	/* constraint_set3 */

static bool tell(void *out, const char *text)
{
	if (out)
		fprintf(out, "%s\r\n", text);
	return true;
}

static bool is_rext_intra(uint32_t profile)
{
	return (profile & 0xff0200ff) == 0x01020004;
}

/* ---- limits ---- */
/* bits per second and unit of the level tables; -1: profile without one */
static uint32_t cpb_factor(uint32_t profile)
{
	static const struct { uint32_t profile; uint16_t factor; } factors[] = {
#if ENC_T40	/* VCL factors; T31 has those for NAL units */
		{ 0x00000042, 1000 }, { 0x0000004d, 1000 }, { 0x00000058, 1000 },
		{ 0x00000064, 1250 }, { 0x0000006e, 3000 }, { 0x0000007a, 4000 },
#else
		{ 0x00000042, 1200 }, { 0x0000004d, 1200 }, { 0x00000058, 1200 },
		{ 0x00000064, 1500 }, { 0x0000006e, 3600 }, { 0x0000007a, 4800 },
#endif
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
	uint32_t factor = cpb_factor(ch->eProfile);

	if (AL_IS_AVC(ch->eProfile))
		return factor * AL_AVC_GetMaxCPBSize(ch->uLevel);
	if (AL_IS_HEVC(ch->eProfile))
		return factor * AL_HEVC_GetMaxCPBSize(ch->uLevel, ch->uTier);
	return 0;
}

static bool level_exists(uint32_t profile, int level)
{
	static const uint8_t avc[] = { 10, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52, 60, 61, 62 };
	static const uint8_t hevc[] = { 10, 20, 21, 30, 31, 40, 41, 50, 51, 52, 60, 61, 62 };

	if (AL_IS_AVC(profile))
		return memchr(avc, level, sizeof(avc));
	if (AL_IS_HEVC(profile))
		return memchr(hevc, level, sizeof(hevc));
	return AL_IS_JPEG(profile);
}

static int hevc_max_tile_rows(int level)
{
	switch (level) {
	case 10: case 20: case 21: return 1;
	case 30: return 2;
	case 31: return 3;
	case 40: case 41: return 5;
	case 50: case 51: case 52: return 11;
	case 60: case 61: case 62: return 22;
	}
	printf("level:%d\n", level);
	assert(0);
	return 1;
}

/* ---- defaults ---- */
void AL_Settings_SetDefaultRCParam(AL_TRCParam *rc)
{
	rc->eRCMode = AL_RC_CONST_QP;
	rc->uInitialRemDelay = 135000;		/* 1.5 s */
	rc->uCPBSize = 270000;			/* 3 s */
	rc->uFrameRate = 30;
	rc->uClkRatio = 1000;
	rc->uTargetBitRate = 4000000;
	rc->uMaxBitRate = 4000000;
	rc->iInitialQP = -1;
	rc->iMinQP = 0;
	rc->iMaxQP = 51;
	rc->uIPDelta = -1;
	rc->uPBDelta = -1;
	rc->bUseGoldenRef = false;
	rc->uPGoldenDelta = 2;
	rc->uGoldenRefFrequency = 10;
	rc->eOptions = AL_RC_OPT_SCN_CHG_RES | AL_RC_OPT_SC_PREVENTION;
	rc->uMaxPSNR = 4200;
	rc->uMaxPelVal = 255;
	Rtos_Memset(rc->pMaxPictureSize, 0, sizeof(rc->pMaxPictureSize));
}

void AL_Settings_SetDefaults(AL_TEncSettings *s)
{
	static const int32_t lda_factors[6] = { 51, 90, 151, 151, 151, 151 };
#if ENC_T40
	static const int8_t temp_dqp[4] = { 1, 2, 3, 4 };
#endif
	AL_TEncChanParam *ch;

	assert(s);
	Rtos_Memset(s, 0, sizeof(*s));
	ch = &s->tChParam[0];
	ch->eProfile = 0x01000001;		/* HEVC main */
	ch->uLevel = 51;
	ch->ePicFormat = 0x188;			/* 4:2:0, 8 bits */
	ch->uSrcBitDepth = 8;
	ch->eEncOptions = AL_OPT_RDO_COST_MODE;
	ch->eEncTools = AL_OPT_LF | AL_OPT_LF_X_SLICE | AL_OPT_LF_X_TILE;
	ch->iBetaOffset = -1;
	ch->iTcOffset = -1;
	ch->uNumSlices = 1;
	Rtos_Memset(ch->pMeRange, 0xff, sizeof(ch->pMeRange));
	ch->uMaxCuSize = 5;
	ch->uMinCuSize = 3;
	ch->uMaxTuSize = 5;
	ch->uMinTuSize = 2;
	ch->uMaxTransfoDepthIntra = 1;
	ch->uMaxTransfoDepthInter = 1;
	ch->eEntropyMode = AL_MODE_CABAC;
	ch->uSRDThreshold = 15;
#if ENC_T40
	ch->X_Density = 1;
	ch->Y_Density = 1;
#endif
	ch->MaxNumMergeCand = 5;
	ch->eLdaCtrlMode = AL_AUTO_LDA;
	Rtos_Memcpy(ch->LdaFactors, lda_factors, sizeof(lda_factors));
	ch->tGopParam.eMode = AL_GOP_MODE_DEFAULT;
	ch->tGopParam.uGopLength = 30;
	ch->tGopParam.uFreqIDR = INT32_MAX;
#if ENC_T40
	Rtos_Memcpy(ch->tGopParam.tempDQP, temp_dqp, sizeof(temp_dqp));
#endif
	AL_Settings_SetDefaultRCParam(&ch->tRCParam);

	s->eColourDescription = 5;		/* BT.709 */
	s->eTransferCharacteristics = 2;
	s->eColourMatrixCoeffs = 2;
	s->eScalingList = AL_SCL_BY_CODEC;
	s->bForceLoad = true;
	s->NumView = 1;
	s->NumLayer = 1;
}

/* the quality is the QP, 1 to 100 */
void AL_sSettings_SetDefaultJPEGParam(AL_TEncSettings *s)
{
	AL_TEncChanParam *ch = &s->tChParam[0];

	ch->uMaxCuSize = 4;
	ch->tRCParam.iMinQP = 1;
	ch->tRCParam.iMaxQP = 100;
	ch->tGopParam.eMode = AL_GOP_MODE_DEFAULT;
	ch->tGopParam.uGopLength = 1;
	ch->tGopParam.uNumB = 0;
#if ENC_T31
	s->eAspectRatio = AL_ASPECT_RATIO_NONE;
#endif
}

/* what follows from the profile */
void AL_Settings_SetDefaultParam(AL_TEncSettings *s)
{
	AL_TEncChanParam *ch = &s->tChParam[0];

	if (ch->eEncOptions & AL_OPT_SRD)
		ch->tRCParam.eOptions |= AL_RC_OPT_STATIC_SCENE;
	if (ch->tGopParam.bLTRC)
		ch->tGopParam.bEnableLT = true;
	if (AL_IS_AVC(ch->eProfile)) {
		ch->uMaxCuSize = 4;
		ch->eEncTools &= ~AL_OPT_TRANSFO_SKIP;
		if (s->eScalingList == AL_SCL_BY_CODEC)
			s->eScalingList = AL_SCL_FLAT;
	} else if (AL_IS_HEVC(ch->eProfile)) {
		if (s->eScalingList == AL_SCL_BY_CODEC)
			s->eScalingList = AL_SCL_DEFAULT;
		ch->uCabacInitIdc = MIN(ch->uCabacInitIdc, 1);
	} else if (AL_IS_JPEG(ch->eProfile)) {
		AL_sSettings_SetDefaultJPEGParam(s);
	}
}

/* ---- validity: nothing is changed ---- */
static bool profile_exists(uint32_t profile)
{
	static const uint32_t profiles[] = {
		0x00000042, 0x00000242, 0x0000004d, 0x00000064, 0x00001064, 0x00003064,
		0x0000006e, 0x0000086e, 0x0000007a, 0x0000087a,
		0x01000001, 0x01000002, 0x01000003,
		0x01d08004, 0x01d20004, 0x01da0004, 0x01dc8004,
		0x01f08004, 0x01f20004, 0x01fa0004, 0x01fc8004,
#if ENC_T40
		0x01988004, 0x01c08004, 0x01c20004, 0x01e08004, 0x01e20004, 0x01e30004,
#endif
		0x04000000,
	};
	int i;

	for (i = 0; i < ARRAY_LEN(profiles); i++)
		if (profiles[i] == profile)
			return true;
	return false;
}

static bool is_10bit_profile(uint32_t profile)
{
	uint32_t idc = profile & PROFILE_CODEC_IDC;

	return idc == 0x6e || idc == 0x7a || idc == 0x01000002 || (profile & 0xff2000ff) == PROFILE_HEVC_RExt;
}

static int bit_depth(const AL_TEncChanParam *ch)
{
	return MAX(AL_GET_BITDEPTH_LUMA(ch->ePicFormat), AL_GET_BITDEPTH_CHROMA(ch->ePicFormat));
}

static bool is_chroma_offset(int offset)
{
	return offset >= -12 && offset <= 12;
}

static int check_cores(const AL_TEncChanParam *ch, void *out)
{
	AL_NumCoreDiagnostic diag;
	int err = 0;

	if (!ch->uNumCore)
		return 0;
	if (!AL_Constraint_NumCoreIsSane(ch->uEncWidth, ch->uNumCore, ch->uMaxCuSize, &diag)) {
		err++;
		if (out)
			fprintf(out, "Invalid parameter: NumCore. The width should at least be %d CTB per core. With the specified number of core, it is %d CTB per core. (Multi core alignement constraint might be the reason of this error if the CTB are equal)\r\n",
				diag.requiredWidthInCtbPerCore, diag.actualWidthInCtbPerCore);
	}
	if (AL_IS_HEVC(ch->eProfile) && ch->uEncWidth < ch->uNumCore * 256)
		err += tell(out, "Invalid parameter: NumCore. The width should at least be 256 pixels per core for HEVC conformance.");
	return err;
}

static int check_gop(const AL_TEncChanParam *ch, void *out)
{
	const AL_TGopParam *gop = &ch->tGopParam;
	int err = 0, ctb = 1 << ch->uMaxCuSize;

	if (ch->tRCParam.eRCMode == AL_RC_LOW_LATENCY && gop->uNumB)
		err += tell(out, "B Picture not allowed in LOW_LATENCY Mode");
	if (ch->bSubframeLatency && gop->uNumB)
		err += tell(out, "B Picture not allowed in subframe latency");
	if (gop->eMode & AL_GOP_MODE_DEFAULT) {
		if (gop->uGopLength > 1000)
			err += tell(out, "Invalid parameter: Gop.Length");
		if (gop->uNumB > 4)
			err += tell(out, "Invalid parameter: Gop.NumB");
	}
	if (!ch->uNumSlices || ch->uNumSlices > (ch->uEncHeight + ctb / 2) / ctb || ch->uNumSlices > 200 ||
	    (ch->bSubframeLatency && ch->uNumSlices > 32))
		err += tell(out, "Invalid parameter: NumSlices");
	return err;
}

/* after the pictures: offsets of picture and slice together, and the QP with them */
static int check_qp(const AL_TEncSettings *s, const AL_TEncChanParam *ch, void *out)
{
	int err = 0, qp = ch->tRCParam.iInitialQP;

	if (AL_IS_HEVC(ch->eProfile)) {
		if (!is_chroma_offset(ch->iCrPicQpOffset + ch->iCrSliceQpOffset))
			err += tell(out, "Invalid parameter: CrQpOffset");
		if (!is_chroma_offset(ch->iCbPicQpOffset + ch->iCbSliceQpOffset))
			err += tell(out, "Invalid parameter: CbQpOffset");
	} else if (AL_IS_AVC(ch->eProfile)) {
		if (qp >= 0 && s->eQpCtrlMode == AL_QP_CTRL_NONE && s->eQpTableMode == AL_QP_TABLE_NONE) {
			if ((unsigned)(qp + ch->iCrSliceQpOffset) > 51)
				err += tell(out, "Invalid parameter: SliceQP, CrQpOffset");
			if ((unsigned)(qp + ch->iCbSliceQpOffset) > 51)
				err += tell(out, "Invalid parameter: SliceQP, CbQpOffset");
		}
		if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && AL_GET_PROFILE_IDC(ch->eProfile) == 0x42)
			err += tell(out, "!! PYRAMIDAL GOP pattern doesn't allows baseline profile !!");
	}
	if ((s->eQpCtrlMode == AL_QP_CTRL_AUTO || s->eQpCtrlMode == AL_QP_CTRL_ADAPTIVE_AUTO) &&
	    s->eQpTableMode > AL_QP_TABLE_RELATIVE)
		err += tell(out, "!! QP control mode not allowed !!");
	return err;
}

int AL_Settings_CheckValidity(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	const AL_TRCParam *rc = &ch->tRCParam;
	uint32_t profile = ch->eProfile, chroma = AL_GET_CHROMA_MODE(ch->ePicFormat);
	int err = 0, numb = ch->tGopParam.uNumB, res;

	if (!profile_exists(profile))
		err += tell(out, "Invalid parameter: Profile");
	if (is_10bit_profile(profile) && bit_depth(ch) > 8)
		err += tell(out, "The hardware IP doesn't support 10-bit encoding");
	if (chroma == AL_CHROMA_4_4_4 || (ENC_T40 && chroma == AL_CHROMA_4_2_2 && !AL_IS_JPEG(profile)))
		err += tell(out, "The specified ChromaMode is not supported by the IP");
	if (ch->uSrcWidth != ch->uEncWidth || ch->uSrcHeight != ch->uEncHeight)
		err += tell(out, "Different input and output resolutions are not supported by the IP");
	if (!level_exists(profile, ch->uLevel))
		err += tell(out, "Invalid parameter: Level");
	if (((AL_IS_AVC(profile) && (profile & PROFILE_AVC_INTRA)) || is_rext_intra(profile)) &&
	    (ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL))
		err += tell(out, "Pyramidal and IntraProfile is not supported");
	if (ch->uMinCuSize != 3)
		err += tell(out, "Invalid parameter: MinCuSize");
	if ((AL_IS_HEVC(profile) && ch->uMaxCuSize != 5) ||
	    ((AL_IS_AVC(profile) || AL_IS_JPEG(profile)) && ch->uMaxCuSize != 4))
		err += tell(out, "Invalid parameter: MaxCuSize");
	err += check_cores(ch, out);
#if ENC_T40
	if (ch->uEncHeight <= 1 << ch->uMaxCuSize)
		err += tell(out, "Invalid parameter: Height. The height should at least be 2 CTB");
#endif

	if (rc->iInitialQP > (AL_IS_JPEG(profile) ? 100 : 51))
		err += tell(out, "Invalid parameter: SliceQP");
	if (!is_chroma_offset(ch->iCrPicQpOffset))
		err += tell(out, "Invalid parameter: CrQpOffset");
	if (!is_chroma_offset(ch->iCbPicQpOffset))
		err += tell(out, "Invalid parameter: CbQpOffset");
	if ((rc->eRCMode == AL_RC_CBR || rc->eRCMode == AL_RC_VBR) && rc->uTargetBitRate < 10)
		err += tell(out, "Invalid parameter: BitRate");
	err += check_gop(ch, out);

	if (ch->eEncOptions & AL_OPT_FORCE_MV_CLIP) {
		if (s->uClipHrzRange < 64 || s->uClipHrzRange > ch->uEncWidth)
			err += tell(out, "Horizontal clipping range must be between 64 and Picture width! ");
		if (s->uClipVrtRange < 8 || s->uClipVrtRange > ch->uEncHeight)
			err += tell(out, "Vertical clipping range must be between 8 and Picture Height! ");
	}
#if ENC_T40
	if (ch->uL2CacheTolerance > 100)
		err += tell(out, "L2Cache tolerance should be in [0, 100]");
#endif
	res = AL_ParamConstraints_CheckResolution(profile, chroma, ch->uEncWidth, ch->uEncHeight);
	if (res == 1 || res == 2)
		err += tell(out, "Width shall be multiple of 2 on 420 or 422 chroma mode!");
	if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && numb != 3 && numb != 5 && numb != 7 && numb != 15)
		err += tell(out, "!! PYRAMIDAL GOP pattern only allows 3, 5, 7, 15 B Frames !!");
	err += check_qp(s, ch, out);
	if (ch->eVideoMode)
		err += tell(out, "!! Invalid parameter: VideoMode");
	return err;
}

/* ---- coherency: what does not fit together is adjusted ---- */
bool checkProfileCoherency(int depth, int chroma, uint32_t profile)
{
	uint32_t idc = profile & PROFILE_CODEC_IDC;

	if (depth != 8 && !(depth == 10 && is_10bit_profile(profile)))
		return false;
	switch (chroma) {
	case AL_CHROMA_4_0_0:
		return idc == 0x64 || idc == 0x6e || idc == 0x7a || idc == PROFILE_HEVC_RExt ||
		       AL_IS_JPEG(profile);
	case AL_CHROMA_4_2_0:
		return (profile & 0xff0400ff) != 0x01040004;
	case AL_CHROMA_4_2_2:
		return idc == 0x7a || profile == 0x04000000 ||
		       (idc == PROFILE_HEVC_RExt && !(profile & 0xc0000));
#if ENC_T40
	case AL_CHROMA_4_4_4:
		return idc == PROFILE_HEVC_RExt && !(profile & 0x1c0000);
#endif
	}
	return false;
}

uint32_t getMinimumProfile(int codec, int depth, int chroma)
{
	/* 4:0:0, 4:2:0, 4:2:2, 4:4:4 by 8, 10, 12 bits */
	static const uint32_t profiles[2][3][4] = {
		{ { 0x64, 0x242, 0x7a }, { 0x6e, 0x6e, 0x7a } },
#if ENC_T40
		{ { 0x01fc8004, 0x01000001, 0x01f08004, 0x01e08004 },
		  { 0x01dc8004, 0x01000002, 0x01d08004, 0x01c08004 },
		  { 0, 0x01988004, 0x01908004 } },
#else
		{ { 0x01fc8004, 0x01000001, 0x01f08004 }, { 0x01dc8004, 0x01000002, 0x01d08004 } },
#endif
	};
	uint32_t profile;

	assert(codec == AL_CODEC_AVC || codec == AL_CODEC_HEVC);
	assert(depth == 8 || depth == 10 || depth == 12);
	assert(chroma >= AL_CHROMA_4_0_0 && chroma <= AL_CHROMA_4_4_4);
	profile = profiles[codec][depth / 2 - 4][chroma];
	assert(profile);
	return profile;
}

static void limit_range(int16_t *range, int max, void *out)
{
	if (*range > max) {
		tell(out, "The Specified Range is too high !!");
		*range = max;
	}
}

static int adjust_cu_qp_depth(const AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	bool per_cu = s->eQpCtrlMode == AL_QP_CTRL_AUTO || s->eQpCtrlMode == AL_QP_CTRL_ADAPTIVE_AUTO ||
		      s->eQpTableMode == AL_QP_TABLE_RELATIVE || s->eQpTableMode == AL_QP_TABLE_ABSOLUTE;
	int num = 0;

	if (!per_cu) {
		ch->uCuQPDeltaDepth = 0;
		return 0;
	}
	if (ch->uMaxCuSize - ch->uCuQPDeltaDepth < ch->uMinCuSize) {
		num += tell(out, "!! Warning : CuQpDeltaDepth doesn't match MinCUSize !!");
		ch->uCuQPDeltaDepth = ch->uMaxCuSize - ch->uMinCuSize;
	}
	if (ch->uCuQPDeltaDepth > 2) {
		num += tell(out, "!! Warning : CuQpDeltaDepth shall be less then or equal to 2 !");
		ch->uCuQPDeltaDepth = 2;
	}
	return num;
}

static int adjust_bit_rate(AL_TEncChanParam *ch, TFourCC fourcc, void *out)
{
	AL_TRCParam *rc = &ch->tRCParam;
	AL_TDimension dim = { ch->uEncWidth, ch->uEncHeight };
	uint64_t rate;
	int num = 0;

	if (rc->eRCMode == AL_RC_CBR) {
		rc->uMaxBitRate = rc->uTargetBitRate;
	} else if (rc->eRCMode == AL_RC_CAPPED_QUALITY) {
		rc->uTargetBitRate = rc->uMaxBitRate;
	} else if (rc->uMaxBitRate < rc->uTargetBitRate) {
		num += tell(out, "!! Warning specified MaxBitRate has to be greater than or equal to [Target]BitRate and will be adjusted!!");
		rc->uMaxBitRate = rc->uTargetBitRate;
	}
	if (rc->eRCMode == AL_RC_CBR && !AL_IS_JPEG(ch->eProfile)) {
		/* not more than uncompressed */
		rate = (uint64_t)(uint32_t)GetPcmVclNalSize(dim, AL_GetChromaMode(fourcc), bit_depth(ch)) * 8 *
		       rc->uFrameRate;
		if (rate < rc->uTargetBitRate) {
			num += tell(out, "!! Warning specified TargetBitRate is too high for this use case and will be adjusted!!");
			rc->uTargetBitRate = rate;
			rc->uMaxBitRate = rate;
		}
	}
	return num;
}

static int adjust_avc(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out)
{
	int num = 0;

	ch->uMaxTuSize = 3;
	ch->iCbSliceQpOffset = 0;
	ch->iCrSliceQpOffset = 0;
	ch->eEncTools &= ~AL_OPT_WPP;
	if (AL_GET_PROFILE_IDC(ch->eProfile) < 100) {
		ch->uMaxTuSize = 2;
		if (ch->iCrPicQpOffset != ch->iCbPicQpOffset) {
			ch->iCrPicQpOffset = ch->iCbPicQpOffset;
			num += tell(out, "!! The Specified CrQpOffset is not allowed; it will be adjusted!!");
		}
		if (s->eScalingList != AL_SCL_FLAT) {
			s->eScalingList = AL_SCL_FLAT;
			num += tell(out, "!! The specified ScalingList is not allowed; it will be adjusted!!");
		}
		if (AL_GET_CHROMA_MODE(ch->ePicFormat) != AL_CHROMA_4_2_0) {
			ch->ePicFormat = (ch->ePicFormat & 0xf0ff) | AL_CHROMA_4_2_0 << 8;
			num += tell(out, "!! The specified ChromaMode and Profile are not allowed; they will be adjusted!!");
		}
	}
	if (AL_GET_PROFILE_IDC(ch->eProfile) == 0x42 && ch->eEntropyMode == AL_MODE_CABAC) {
		ch->eEntropyMode = AL_MODE_CAVLC;
		num += tell(out, "!! CABAC encoding is not allowed in baseline profile; CAVLC will be used instead !!");
	}
	if ((ch->eProfile == 0x42 || ch->eProfile == 0x242 || ch->eProfile == 0x3064) && ch->tGopParam.uNumB) {
		ch->tGopParam.uNumB = 0;
		num += tell(out, "!! The specified NumB is not allowed in this profile; it will be adjusted!!");
	}
	if (ch->uCuQPDeltaDepth) {
		num += tell(out, "!! In AVC CuQPDeltaDepth is not allowed; it will be adjusted !!");
		ch->uCuQPDeltaDepth = 0;
	}
#if ENC_T31
	if (s->uEnableSEI & AL_SEI_CLL) {
		if (s->uEnableSEI != UINT32_MAX)	/* all: not asked for by name */
			num += tell(out, "!! AVC does not contain Content Light Level SEIs; disabling it !!");
		s->uEnableSEI &= ~AL_SEI_CLL;
	}
#endif

	return num;
}

static int adjust_gop(AL_TGopParam *gop, void *out)
{
	int num = 0, group = gop->uNumB + 1;

	if (gop->eMode == AL_GOP_MODE_LOW_DELAY_B && (gop->uGopLength < 1 || gop->uGopLength > 4)) {
		gop->uGopLength = gop->uGopLength > 4 ? 4 : 1;
		num += tell(out, "!! The specified Gop.Length value in low delay B mode is not allowed, value will be adjusted !!");
	}
	if ((gop->eMode & AL_GOP_MODE_PYRAMIDAL) && gop->uGopLength % group) {
		gop->uGopLength = (gop->uGopLength + group - 1) / group * group;
		num += tell(out, "!! The specified Gop.Length value in pyramidal gop mode is not reachable, value will be adjusted !!");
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
	bool hevc = AL_IS_HEVC(ch->eProfile);
	int num = 0, qp = ch->tRCParam.iInitialQP;

	if ((s->eQpCtrlMode != AL_QP_CTRL_AUTO && s->eQpCtrlMode != AL_QP_CTRL_ADAPTIVE_AUTO) || qp < 0 ||
	    AL_IS_JPEG(ch->eProfile))
		return 0;
	if (!fits_auto_qp(qp + ch->iCrPicQpOffset + (hevc ? ch->iCrSliceQpOffset : 0))) {
		ch->iCrSliceQpOffset = 0;
		ch->iCrPicQpOffset = 0;
		num += tell(out, "!!With this QPControlMode, this CrQPOffset cannot be set for this SliceQP!!");
	}
	if (!fits_auto_qp(qp + ch->iCbPicQpOffset + (hevc ? ch->iCbSliceQpOffset : 0))) {
		ch->iCbSliceQpOffset = 0;
		ch->iCbPicQpOffset = 0;
		num += tell(out, "!!With this QPControlMode, this CbQPOffset cannot be set for this SliceQP!!");
	}
	return num;
}

static int adjust_long_term(AL_TGopParam *gop, void *out)
{
	int num = 0;

	if (gop->uFreqLT && !gop->bEnableLT) {
		gop->bEnableLT = true;
		num += tell(out, "!! Enabling long term references as a long term frequency is provided !!");
	}
	if ((gop->eMode & AL_GOP_MODE_PYRAMIDAL) && gop->bEnableLT) {
		gop->bEnableLT = false;
		gop->uFreqLT = 0;
		num += tell(out, "!! Long Term reference are not allowed with PYRAMIDAL GOP, it will be adjusted !!");
	}
	return num;
}

/* 0xff: no level is enough */
static uint8_t minimum_level(const AL_TEncChanParam *ch)
{
	const AL_TRCParam *rc = &ch->tRCParam;
	uint32_t unit = cpb_factor(ch->eProfile);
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
	if ((ch->eProfile & PROFILE_CODEC_IDC) == PROFILE_HEVC_RExt &&
	    (ch->eProfile & 0xff0080ff) != 0x01008004)
		unit *= 2;
	size = ch->uEncWidth * ch->uEncHeight;
	level = AL_HEVC_GetLevelFromFrameSize(size);
	level = MAX(level, AL_HEVC_GetLevelFromPixRate(rc->uFrameRate * size));
	level = MAX(level, AL_HEVC_GetLevelFromBitrate((rc->uMaxBitRate + unit - 1) / unit, ch->uTier));
	level = MAX(level, AL_HEVC_GetLevelFromDPBSize(dpb, rc->uFrameRate * size));
	return MAX(level, AL_HEVC_GetLevelFromTileCols(ch->uNumCore));
}

static int adjust_slices_to_tiles(AL_TEncChanParam *ch, void *out)
{
	AL_CoreConstraint c;
	int cores = ch->uNumCore, max;

	AL_CoreConstraint_Init(&c, ENC_T40 ? 1200000000 : 800000000, 10, 3400, 0, ENC_T40 ? 4096 : 2592);
	if (!cores)
		cores = AL_CoreConstraint_GetExpectedNumberOfCores(&c, ch->uEncWidth, ch->uEncHeight,
								   ch->tRCParam.uFrameRate * 1000,
								   ch->tRCParam.uClkRatio);
	if (cores < 2)
		return 0;
	max = hevc_max_tile_rows(ch->uLevel);
	if (ch->uNumSlices <= max)
		return 0;
	ch->uNumSlices = max;
	return tell(out, "!!With this Configuration, this NumSlices cannot be set!!");
}

/* number of adjustments; -1: no level is high enough */
static int adjust_level(AL_TEncChanParam *ch, void *out)
{
	static const char too_high[] =
		"!! The specified configuration requires a level too high for the IP encoder!!";
	AL_TRCParam *rc = &ch->tRCParam;
	uint8_t level = minimum_level(ch);
	uint32_t max;
	int num = 0;

	if (level == 0xff) {
		tell(out, too_high);
		return -1;
	}
	if (ch->uLevel < level) {
		num += tell(out, level_exists(ch->eProfile, level) ?
			    "!! The specified Level is too low and will be adjusted !!" : too_high);
		ch->uLevel = level;
	}
	if (AL_IS_HEVC(ch->eProfile) && ch->uLevel < 40)
		ch->uTier = 0;
	if (rc->eRCMode != AL_RC_CONST_QP) {
		max = AL_sSettings_GetMaxCPBSize(ch);
		if ((uint64_t)rc->uCPBSize * rc->uMaxBitRate / 90000 > max) {
			num += tell(out, "!! Warning specified CPBSize is higher than the Max CPBSize allowed for this level and will be adjusted !!");
			rc->uCPBSize = max * 90000ull / rc->uMaxBitRate;
		}
	}
	return num;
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
	AL_TGopParam *gop = &ch->tGopParam, *gop0 = &s->tChParam[0].tGopParam;
	AL_TRCParam *rc = &ch->tRCParam;
	int num, res, max_b, depth = bit_depth(ch);
	int hrz_max = AL_IS_AVC(ch->eProfile) ? 16 : 32, vrt_max = hrz_max / 2;

	assert(s);
	num = AL_GetBitDepth(fourcc) < depth;
	if (gop->eMode == AL_GOP_MODE_DEFAULT) {
		max_b = MAX(gop->uGopLength - 2, 0);
		if (gop->uNumB > max_b) {
			tell(out, "!! Warning : number of B frames per GOP is too high");
			gop->uNumB = max_b;
		}
	}
	if (!checkProfileCoherency(depth, AL_GET_CHROMA_MODE(ch->ePicFormat), s->tChParam[0].eProfile)) {
		num += tell(out, "!! Warning : Adapting profile to support bitdepth and chroma mode");
		s->tChParam[0].eProfile = getMinimumProfile(AL_GET_CODEC(s->tChParam[0].eProfile), depth,
							    AL_GET_CHROMA_MODE(ch->ePicFormat));
	}
	num += adjust_cu_qp_depth(s, ch, out);
	num += adjust_bit_rate(ch, fourcc, out);
	limit_range(&ch->pMeRange[1][0], hrz_max, out);
	limit_range(&ch->pMeRange[1][1], hrz_max, out);
	limit_range(&ch->pMeRange[0][0], vrt_max, out);
	limit_range(&ch->pMeRange[0][1], vrt_max, out);
	if (ch->uSliceSize && (ch->eEncTools & AL_OPT_WPP)) {
		ch->eEncTools &= ~AL_OPT_WPP;
		num += tell(out, "!! Wavefront Parallel Processing is not allowed with SliceSize; it will be adjusted!!");
	}
	if ((AL_IS_AVC(ch->eProfile) && (ch->eProfile & PROFILE_AVC_INTRA)) || is_rext_intra(ch->eProfile)) {
#if ENC_T40
		if (ch->eEncOptions & AL_OPT_L2_CACHE) {
			ch->eEncOptions &= ~AL_OPT_L2_CACHE;
			num += tell(out, "!! L2 Cache shall be disabled for Intra only profile; it will be adjusted!!");
		}
#endif
		if (gop->uGopLength > 1) {
			gop->uGopLength = 0;
			num += tell(out, "!! Gop.Length shall be set to 0 or 1 for Intra only profile; it will be adjusted!!");
		}
		if (gop->uFreqIDR > 1) {
			gop->uFreqIDR = 0;
			num += tell(out, "!! Gop.uFreqIDR shall be set to 0 or 1 for Intra only profile; it will be adjusted!!");
		}
	}
	if (AL_IS_AVC(ch->eProfile))
		num += adjust_avc(s, ch, out);
	num += adjust_gop(gop, out);
	num += adjust_qp_offsets(s, ch, out);
	num += adjust_long_term(gop, out);

	if (!AL_IS_JPEG(ch->eProfile)) {
		res = adjust_level(ch, out);
		if (res < 0)
			return -1;
		num += res;
	}
	if (rc->uCPBSize < rc->uInitialRemDelay) {
		num += tell(out, "!! Warning specified InitialDelay is bigger than CPBSize and will be adjusted !!");
		rc->uInitialRemDelay = rc->uCPBSize;
	}
	if (AL_IS_HEVC(ch->eProfile))
		num += adjust_slices_to_tiles(ch, out);

	/* from here on nothing is counted */
	if (gop->eGdrMode == AL_GDR_VERTICAL)
		ch->eEncTools |= AL_OPT_CONST_INTRA_PRED;
	if (gop0->bLTRC && gop0->eMode != AL_GOP_MODE_DEFAULT && gop0->eMode != AL_GOP_MODE_LOW_DELAY_P) {
		gop0->bLTRC = false;
		tell(out, "!! LTRC is not allowed in this configuration, it is disabled !!");
	}
	if (rc->eRCMode == AL_RC_CONST_QP && rc->iInitialQP < 0)
		rc->iInitialQP = 30;
	if ((ch->eEncOptions & AL_OPT_SRD) && (ch->uSRDThreshold == 0 || ch->uSRDThreshold == 255)) {
		tell(out, "!! SRD threshold range is [1:254], value will be adjusted !!");
		ch->uSRDThreshold = ch->uSRDThreshold ? 254 : 1;
	}
	complete_max_sizes(rc->pMaxPictureSize);
#if ENC_T40
	if (AL_IS_JPEG(ch->eProfile)) {
		if (s->eAspectRatio == AL_ASPECT_RATIO_4_3 || s->eAspectRatio == AL_ASPECT_RATIO_16_9)
			tell(out, "!! Ignoring frame aspect ratio (AspectRatio) in JPEG. JPEG only allows pixel ratio parameters (AspectRatioUnit/X_Density/Y_Density) !!");
		s->eAspectRatio = AL_ASPECT_RATIO_NONE;
	}
#endif
	return num;
}
#endif
