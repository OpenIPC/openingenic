/* SPDX-License-Identifier: MIT */
/* The noise unit before the encoder of T10 and T20: its registers for one picture. */
#include <string.h>

#include "../../ncu/ncu_params.h"
#include "helix_t20.h"

#define NCU_CTRL	0x08
#define NCU_LUM_CUT	0x0c
#define NCU_SIZE	0x10
#define NCU_R14		0x14
#define NCU_RAW_BA	0x24
#define NCU_RAW_STRD	0x28
#define NCU_LAST_BA	0x2c
#define NCU_LAST_STRD	0x30
#define NCU_OUT_BA	0x34
#define NCU_OUT_STRD	0x38
#define NCU_PSN_BA	0x3c
#define NCU_PSN_STRD	0x40
#define NCU_REF_BA	0x4c
#define NCU_REF_STRD	0x50
#define NCU_LUM_WINDOW	0x80
#define NCU_DK_LUM	0x84	/* dark parts of the picture */
#define NCU_DK_HV	0x88
#define NCU_DK_TDNS	0x8c
#define NCU_DK_TDNS2	0x90
#define NCU_DK_SDNS	0x98
#define NCU_DK_SDNS2	0x9c
#define NCU_BR_LUM	0xa0	/* bright parts */
#define NCU_BR_HV	0xa4
#define NCU_BR_TDNS	0xa8
#define NCU_BR_TDNS2	0xac
#define NCU_BR_SDNS	0xb4
#define NCU_BR_SDNS2	0xb8
#define NCU_EDGE	0xbc
#define NCU_TDNS_MODE	0xc0
#define NCU_PSN		0xc4
#define NCU_TDNS	0xc8
#define NCU_PSN2	0xcc
#define NCU_TDNS2	0xd0
#define NCU_MV		0xd4
#define NCU_SMO		0xd8	/* smooth areas, areas with texture, */
#define NCU_TEX		0xe0
#define NCU_SMO_MO	0xe8	/* and both in motion */
#define NCU_TEX_MO	0x100
#define NCU_SHRP	0x108
#define NCU_SHRP_STRE	0x10c
#define NCU_SHRP_ROOF	0x110

#define TDNS_THRES_MAX	3188
#define SDNS_THRES_MAX	255

struct pairs {
	uint32_t *p;
};

static void put(struct pairs *l, uint32_t reg, uint32_t val)
{
	*l->p++ = reg;
	*l->p++ = val;
}

/* The parameters give the lower threshold and how far the upper one is above it. */
static uint32_t upper(uint32_t min, uint32_t above, uint32_t limit)
{
	return min + above < limit ? min + above : limit;
}

/* A value too large for its field runs into the next one, as in the original. */
static uint32_t two(uint32_t high, uint32_t low)
{
	return high << 16 | low;
}

static uint32_t hv_aa(uint32_t hv, uint32_t hv_step, uint32_t hv_dir,
		      uint32_t aa, uint32_t aa_step, uint32_t aa_dir)
{
	return hv | hv_step << 8 | hv_dir << 11 | aa << 16 | aa_step << 24 | aa_dir << 27;
}

static void put_addresses(struct pairs *l, const struct ncu_picture *p)
{
	uint32_t w = p->width;

	put(l, NCU_SIZE, two(w, p->height));
	put(l, NCU_R14, 0xffff);
	put(l, NCU_RAW_BA, p->raw);
	put(l, NCU_RAW_STRD, w);
	/* the result of the picture before is still where the new one goes */
	put(l, NCU_LAST_BA, p->out);
	put(l, NCU_LAST_STRD, w);
	put(l, NCU_OUT_BA, p->out);
	put(l, NCU_PSN_BA, p->noise);
	put(l, NCU_PSN_STRD, w >> 1);
	put(l, NCU_OUT_STRD, w);
	put(l, NCU_REF_BA, p->out);
	put(l, NCU_REF_STRD, w);
}

static void put_dark(struct pairs *l, const struct ncu_params *n)
{
	put(l, NCU_DK_LUM, two(n->ncu_dk_shrp_stre, n->ncu_dk_y_thres));
	put(l, NCU_DK_HV, hv_aa(n->ncu_sdns_dk_hv_thres, n->ncu_sdns_dk_hv_thres_step,
				n->ncu_sdns_dk_hv_thres_dir, n->ncu_sdns_dk_aa_thres,
				n->ncu_sdns_dk_aa_thres_step, n->ncu_sdns_dk_aa_thres_dir));
	put(l, NCU_DK_TDNS, two(upper(n->ncu_dk_tdns_min_thres, n->ncu_dk_tdns_peak_adjust,
				      TDNS_THRES_MAX), n->ncu_dk_tdns_min_thres));
	put(l, NCU_DK_TDNS2, two(n->ncu_dk_tdns_slope, n->ncu_dk_tdns_strength));
	put(l, NCU_DK_SDNS, 1 | (uint32_t)n->ncu_sdns_dk_window << 2 |
			    (uint32_t)n->ncu_sdns_dk_min_thres << 3 |
			    (uint32_t)n->ncu_sdns_dk_thres_step << 11 |
			    (uint32_t)n->ncu_sdns_dk_thres_dir << 14 |
			    upper(n->ncu_sdns_dk_min_thres, n->ncu_sdns_dk_peak_adjust,
				  SDNS_THRES_MAX) << 16);
	put(l, NCU_DK_SDNS2, two(n->ncu_sdns_dk_strength, n->ncu_sdns_dk_slope));
}

static void put_bright(struct pairs *l, const struct ncu_params *n)
{
	put(l, NCU_BR_LUM, two(n->ncu_br_shrp_stre, n->ncu_br_y_thres));
	put(l, NCU_BR_HV, hv_aa(n->ncu_sdns_br_hv_thres, n->ncu_sdns_br_hv_thres_step,
				n->ncu_sdns_br_hv_thres_dir, n->ncu_sdns_br_aa_thres,
				n->ncu_sdns_br_aa_thres_step, n->ncu_sdns_br_aa_thres_dir));
	put(l, NCU_BR_TDNS, two(upper(n->ncu_br_tdns_min_thres, n->ncu_br_tdns_peak_adjust,
				      TDNS_THRES_MAX), n->ncu_br_tdns_min_thres));
	put(l, NCU_BR_TDNS2, two(n->ncu_br_tdns_slope, n->ncu_br_tdns_strength));
	put(l, NCU_BR_SDNS, 1 | (uint32_t)n->ncu_sdns_br_window << 2 |
			    (uint32_t)n->ncu_sdns_br_min_thres << 3 |
			    (uint32_t)n->ncu_sdns_br_thres_step << 11 |
			    (uint32_t)n->ncu_sdns_br_thres_dir << 14 |
			    upper(n->ncu_sdns_br_min_thres, n->ncu_sdns_br_peak_adjust,
				  SDNS_THRES_MAX) << 16);
	put(l, NCU_BR_SDNS2, two(n->ncu_sdns_br_strength, n->ncu_sdns_br_slope));
}

/* One of the four kinds of area. Bit 0, "central", stays off: the original never sets it. */
static void put_area(struct pairs *l, uint32_t reg, uint32_t mode, uint32_t min, uint32_t above,
		     uint32_t slope, uint32_t strength)
{
	put(l, reg, mode << 1 | min << 16 | upper(min, above, SDNS_THRES_MAX) << 24);
	put(l, reg + 4, two(slope, strength));
}

void ncu_list(uint32_t list[2 * NCU_LIST_PAIRS], const struct ncu_picture *p, const struct ncu_params *n)
{
	/* the file has values for the picture's own size and for a scaled one */
	bool own = p->width == (uint32_t)n->ori_width;
	uint32_t sdns_en = own ? n->ncu_sdns_en : n->ncu_sdns_en_ds;
	uint32_t mv_thres = own ? n->ncu_sdns_mv_thres : n->ncu_sdns_mv_thres_ds;
	uint32_t hv_thres = own ? n->ncu_sdns_hv_thres : n->ncu_sdns_hv_thres_ds;
	uint32_t smo_mo_min = own ? n->ncu_sdns_smo_mo_min_thres : n->ncu_sdns_smo_mo_min_thres_ds;
	uint32_t tex_mo_min = own ? n->ncu_sdns_tex_mo_min_thres : n->ncu_sdns_tex_mo_min_thres_ds;
	struct pairs l = { list };

	memset(list, 0, 2 * NCU_LIST_PAIRS * sizeof(*list));
	put(&l, NCU_CTRL, 0x60 | (uint32_t)n->ncu_tdns_en | sdns_en << 2 |
			  (uint32_t)n->ncu_sdns_mv_use_en << 3 | (uint32_t)n->ncu_shrp_en << 4 |
			  (uint32_t)p->first << 13);
	put(&l, NCU_LUM_CUT, (uint32_t)n->ncu_high_cut << 8 | n->ncu_low_cut);
	put_addresses(&l, p);
	put(&l, NCU_LUM_WINDOW, n->lum_calc_window);
	put_dark(&l, n);
	put_bright(&l, n);
	put(&l, NCU_EDGE, (uint32_t)n->ncu_sdns_edge_calc_abs_mode |
			  (uint32_t)n->ncu_sdns_edge_calc_window << 1 |
			  (uint32_t)n->ncu_sdns_edge_cmp_mode << 2 | hv_thres << 4 |
			  (uint32_t)n->ncu_sdns_hv_ratio << 12 | (uint32_t)n->ncu_sdns_aa_thres << 20);
	put(&l, NCU_TDNS_MODE, n->ncu_tdns_abs_mode);
	put(&l, NCU_PSN, two(n->ncu_psn_stre_max, n->ncu_psn_number));
	put(&l, NCU_TDNS, two(n->ncu_tdns_slope, n->ncu_tdns_strength));
	put(&l, NCU_PSN2, two(n->ncu_psn_incr_stre_max, n->ncu_psn_incr_stre));
	put(&l, NCU_TDNS2, two(upper(n->ncu_tdns_min_thres, n->ncu_tdns_peak_adjust, TDNS_THRES_MAX),
			       n->ncu_tdns_min_thres));
	put(&l, NCU_MV, mv_thres);
	put_area(&l, NCU_SMO, n->ncu_sdns_smo_window, n->ncu_sdns_smo_min_thres,
		 n->ncu_sdns_smo_peak_adjust, n->ncu_sdns_smo_slope, n->ncu_sdns_smo_strength);
	put_area(&l, NCU_TEX, n->ncu_sdns_tex_window | (uint32_t)n->ncu_sdns_tex_use_edge << 1,
		 n->ncu_sdns_tex_min_thres, n->ncu_sdns_tex_peak_adjust,
		 n->ncu_sdns_tex_slope, n->ncu_sdns_tex_strength);
	put_area(&l, NCU_SMO_MO, n->ncu_sdns_smo_mo_window, smo_mo_min,
		 n->ncu_sdns_smo_mo_peak_adjust, n->ncu_sdns_smo_mo_slope, n->ncu_sdns_smo_mo_strength);
	put_area(&l, NCU_TEX_MO, n->ncu_sdns_tex_mo_window | (uint32_t)n->ncu_sdns_tex_mo_use_edge << 1,
		 tex_mo_min, n->ncu_sdns_tex_mo_peak_adjust,
		 n->ncu_sdns_tex_mo_slope, n->ncu_sdns_tex_mo_strength);
	put(&l, NCU_SHRP, 1 | (uint32_t)n->ncu_shrp_mode << 1 | (uint32_t)n->ncu_shrp_mask_mode << 2);
	/* the original takes low_stre for alias_low_stre as well */
	put(&l, NCU_SHRP_STRE, (uint32_t)n->ncu_shrp_low_stre | (uint32_t)n->ncu_shrp_high_stre << 8 |
			       (uint32_t)n->ncu_shrp_low_stre << 16 |
			       (uint32_t)n->ncu_shrp_alias_high_stre << 24);
	put(&l, NCU_SHRP_ROOF, two(n->ncu_shrp_high_roof, n->ncu_shrp_low_roof));
}
