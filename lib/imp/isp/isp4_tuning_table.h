/* SPDX-License-Identifier: MIT */
/*
 * T40 and T41: the controls that do no more than hand a pointer to the driver.
 *
 *   SET(name, cid, text)	the driver reads there
 *   GET(name, cid, text)	it writes there
 *
 * The text is what the message of an error has after "MSG: ioctl "; some name
 * something else, as in the original. IMAGE() is for the ones that follow the
 * rule: T40 tells setting from getting, T41 does not. Before the name stands
 * which of the two chips has it: BOTH, T40 or T41.
 */
#ifdef CHIP_T40
#define IMAGE(what, dir)	"IMAGE_TUNING_CID_" what "(" dir ")!\n"
#define PLAIN(t40, t41)		"IMAGE_TUNING_CID_" t40 "!\n"
#define OWN(t40, t41)		t40
#else
#define IMAGE(what, dir)	"IMAGE_TUNING_CID_" what "!\n"
#define PLAIN(t40, t41)		"IMAGE_TUNING_CID_" t41 "!\n"
#define OWN(t40, t41)		t41
#endif

/* statistics */
BOTH(SET, IMP_ISP_Tuning_SetStatisConfig, 0x08000000, IMAGE("STATIS_CONFIG", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetStatisConfig, 0x08000000, IMAGE("STATIS_CONFIG", "GET"))
BOTH(GET, IMP_ISP_Tuning_GetAeStatistics, 0x08000022, IMAGE("AE_STATIS", "GET"))
BOTH(GET, IMP_ISP_Tuning_GetAwbStatistics, 0x08000011, IMAGE("AWB_STATIS", "GET"))
BOTH(GET, IMP_ISP_Tuning_GetAwbGlobalStatistics, 0x08000013, IMAGE("AWB_GLOBAL_STATIS", "GET"))
BOTH(GET, IMP_ISP_Tuning_GetAfStatistics, 0x08000031, IMAGE("AF_STATIS", "GET"))
BOTH(GET, IMP_ISP_Tuning_GetAFMetricesInfo, 0x08000034,
     OWN("IMAGE_TUNING_CID_AF_METRIC_INFO!\n", "IMP_ISP_Tuning_GetMask!\n"))

/* white balance */
BOTH(SET, IMP_ISP_Tuning_SetAwbAttr, 0x08000010, IMAGE("AWB_ATTR", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAwbAttr, 0x08000010, IMAGE("AWB_ATTR", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetAwbWeight, 0x08000012, IMAGE("AWB_WEIGHT", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAwbWeight, 0x08000012, IMAGE("AWB_WEIGHT", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetFaceAwb, 0x08000014, "IMAGE_TUNING_CID_FACE_AWB_CONTROL!\n")
BOTH(GET, IMP_ISP_Tuning_GetFaceAwb, 0x08000014, "IMAGE_TUNING_CID_FACE_AWB_CONTROL!\n")
T41(SET, IMP_ISP_Tuning_Awb_SetRgbCoefft, 0x08000098, "IMAGE_TUNING_CID_COEFFTWB_ATTR!\n")
T41(GET, IMP_ISP_Tuning_Awb_GetRgbCoefft, 0x08000098, "IMAGE_TUNING_CID_COEFFTWB_ATTR!\n")

/* exposure */
BOTH(SET, IMP_ISP_Tuning_SetAeWeight, 0x08000021, IMAGE("AE_WEIGHT", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAeWeight, 0x08000021, IMAGE("AE_WEIGHT", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetAeExprInfo, 0x08000023, IMAGE("AE_EXPR_INFO", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAeExprInfo, 0x08000023, IMAGE("AE_EXPR_INFO", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetAeScenceAttr, 0x08000024, IMAGE("AE_SCENCE_ATTR", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAeScenceAttr, 0x08000024,
     OWN("IMAGE_TUNING_CID_AE_SCENCE_ATTR(GET)!", "IMAGE_TUNING_CID_AE_SCENCE_ATTR!"))
BOTH(SET, IMP_ISP_Tuning_SetFaceAe, 0x08000035, PLAIN("FACE_AE_CONTROL", "SMART_AE_CONTROL"))
BOTH(GET, IMP_ISP_Tuning_GetFaceAe, 0x08000035, PLAIN("FACE_AE_CONTROL", "SMART_AE_CONTROL"))
BOTH(GET, IMP_ISP_Tuning_GetAntiFlickerAttr, CID_ANTIFLICKER, IMAGE("AE_ANTIFLICKER_ATTR", "GET"))
T41(SET, IMP_ISP_Tuning_SetAeExpList, 0x08000027, "IMAGE_TUNING_CID_AE_EXP_LIST(SET) error!\n")
T41(GET, IMP_ISP_Tuning_GetAeExpList, 0x08000027, "IMAGE_TUNING_CID_AE_EXP_LIST(GET) error!\n")

/* focus */
BOTH(SET, IMP_ISP_Tuning_SetAfWeight, 0x08000032, IMAGE("AF_WEIGHT", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetAfWeight, 0x08000032, IMAGE("AF_WEIGHT", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetAutoZoom, 0x08000077,
     OWN("IIMAGE_TUNING_CID_AUTOZOOM_CONTROL (SET)!\n", "IMP_ISP_Tuning_SetAutoZoom!\n"))
BOTH(GET, IMP_ISP_Tuning_GetAutoZoom, 0x08000077,
     OWN("IMAGE_TUNING_CID_AUTOZOOM_CONTROL(GET)!\n", "IMP_ISP_Tuning_SetAutoZoom!\n"))

/* the picture */
BOTH(GET, IMP_ISP_Tuning_GetGammaAttr, CID_GAMMA, IMAGE("GAMMA_ATTR", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetWdrOutputMode, 0x08000054, "IMAGE_TUNING_CID_WDR_OUTPUT_MODE!\n")
BOTH(GET, IMP_ISP_Tuning_GetWdrOutputMode, 0x08000054, "IMAGE_TUNING_CID_WDR_OUTPUT_MODE!\n")
T40(SET, IMP_ISP_Tuning_SetHLDCAttr, 0x08000097, "IMAGE_TUNING_CID_HLDC_ATTR!\n")
T40(GET, IMP_ISP_Tuning_GetHLDCAttr, 0x08000097, "IMAGE_TUNING_CID_HLDC_ATTR!\n")
T40(SET, IMP_ISP_Tuning_SetFixedContraster, 0x08000098, "IMAGE_TUNING_CID_BCSH_SET_FIXED_CONTRAST!\n")
T41(GET, IMP_ISP_Tuning_GetHVFLIP, CID_HVFLIP, "IMAGE_TUNING_CID_HV_FLIP!\n")
T41(SET, IMP_ISP_SetCsccrMode, 0x08000097, "IMAGE_TUNING_CID_CSCCR_ATTR(SET) error!\n")
T41(GET, IMP_ISP_GetCsccrMode, 0x08000097, "IMAGE_TUNING_CID_CSCCR_ATTR(GET) error!\n")

/* parts of the ISP: off, or how strong */
BOTH(SET, IMP_ISP_Tuning_SetModuleControl, 0x08000072,
     OWN(" IMAGE_TUNING_CID_MODULE_CONTROL(SET)!\n", " IMP_ISP_Tuning_SetModuleControl!\n"))
BOTH(GET, IMP_ISP_Tuning_GetModuleControl, 0x08000072, IMAGE("MODULE_CONTROL", "GET"))
BOTH(SET, IMP_ISP_Tuning_SetModule_Ratio, 0x080000a4, IMAGE("MODULE_RATIO", "SET"))
BOTH(GET, IMP_ISP_Tuning_GetModule_Ratio, 0x080000a4, IMAGE("MODULE_RATIO", "GET"))

/* pictures over the picture */
T40(SET, IMP_ISP_SetOSDAttr, 0x080000a1, "IMAGE_TUNING_CID_OSD_ATTR!\n")
T40(GET, IMP_ISP_GetOSDAttr, 0x080000a1, "IMAGE_TUNING_CID_OSD_ATTR!\n")
T40(SET, IMP_ISP_SetSingleOSDAttr, 0x080000a2, "IMAGE_TUNING_CID_SINGLE_OSD_ATTR!\n")
T40(GET, IMP_ISP_GetSingleOSDAttr, 0x080000a2, "IMAGE_TUNING_CID_SINGLE_OSD_ATTR!\n")
T41(SET, IMP_ISP_Tuning_SetOSDAttr, 0x080000a1, "IMAGE_TUNING_CID_OSD_ATTR!\n")
T41(GET, IMP_ISP_Tuning_GetOSDAttr, 0x080000a1, "IMAGE_TUNING_CID_OSD_ATTR!\n")
T41(SET, IMP_ISP_Tuning_SetOSDBlock, 0x080000a2, "IMAGE_TUNING_CID_OSD_BLOCK_ATTR!\n")
T41(GET, IMP_ISP_Tuning_GetOSDBlock, 0x080000a2, "IMAGE_TUNING_CID_OSD_BLOCK_ATTR!\n")

#undef IMAGE
#undef PLAIN
#undef OWN
