/*
 * The T31 ISP firmware's tuning interface.
 *
 * A tuning tool reads and writes the parameter arrays of the running
 * firmware, over a netlink socket one array at a time, and over the
 * /dev/tisp character device one module at a time.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <net/net_namespace.h>
#include <net/sock.h>

#include "include/tx-isp-debug.h"
#include "tiziano-core.h"

#define TISP_NETLINK_PROTO	23
#define TISP_NETLINK_PORT	50	/* the tuning tool's port id */
#define TISP_DEV_NAME		"tisp"

/* the physical address of the ISP core's registers */
#define TISP_REG_BASE		0x13300000

/* ------------------------------ netlink ------------------------------ */

static struct sock *nlsk;
void *net_event_process;

static void netlink_rcv_msg(struct sk_buff *skb)
{
	tisp_net_event process = net_event_process;
	struct nlmsghdr *nlh;

	if (skb->len < NLMSG_HDRLEN)
		return;
	nlh = nlmsg_hdr(skb);
	if (nlh->nlmsg_len < NLMSG_HDRLEN || nlh->nlmsg_len > skb->len)
		return;
	if (process)
		process(NLMSG_DATA(nlh), nlh->nlmsg_len - NLMSG_HDRLEN);
}

struct netlink_kernel_cfg nlcfg = {
	.input = netlink_rcv_msg,
};

int netlink_send_msg(void *msg, u16 len)
{
	struct sk_buff *skb;
	struct nlmsghdr *nlh;

	skb = private_nlmsg_new(len, GFP_ATOMIC);
	if (!skb) {
		ISP_ERROR("%s,%d: netlink_alloc_skb error\n", __func__, __LINE__);
		return -1;
	}
	nlh = private_nlmsg_put(skb, 0, 0, TISP_NETLINK_PROTO, len, 0);
	if (!nlh) {
		ISP_ERROR("%s,%d: nlmsg_put() error\n", __func__, __LINE__);
		kfree_skb(skb);
		return -1;
	}
	memcpy(NLMSG_DATA(nlh), msg, len);
	return private_netlink_unicast(nlsk, skb, TISP_NETLINK_PORT, MSG_DONTWAIT);
}

int tisp_netlink_event_set_cb(void *cb)
{
	net_event_process = cb;
	return 0;
}

int tisp_netlink_init(void)
{
	nlsk = private_netlink_kernel_create(&init_net, TISP_NETLINK_PROTO, &nlcfg);
	if (!nlsk) {
		ISP_ERROR("%s,%d: create netlink socket error.\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

void tisp_netlink_exit(void)
{
	if (nlsk && nlsk->sk_socket)
		private_sock_release(nlsk->sk_socket);
	nlsk = NULL;	/* it is freed now, and this may be called again */
}

/* --------------------------- parameter arrays -------------------------- */

/* The parameter ids first..last belong to one module. */
struct tisp_param_range {
	u16 first;
	u16 last;
	tisp_array_get get;
	tisp_array_set set;
};

#define PARAM_RANGE(name, a, b) \
	{ a, b, tisp_##name##_param_array_get, tisp_##name##_param_array_set }

static const struct tisp_param_range param_ranges[] = {
	PARAM_RANGE(ae, 0, TISP_ID_ae1_comp_ev_list),
	PARAM_RANGE(awb, TISP_ID_awb_awb_parameter, TISP_ID_awb_ls_w_lut),
	PARAM_RANGE(gamma, TISP_ID_gamma_rgb_lut_saddr, TISP_ID_gamma_rgb_lut_wdr_saddr),
	PARAM_RANGE(gib, TISP_ID_gib_config_line, TISP_ID_gib_deir_matrix_l),
	PARAM_RANGE(lsc, TISP_ID_lsc_lut_num, TISP_ID_lsc_mean_en),
	PARAM_RANGE(dmsc, TISP_ID_dmsc_uu_np_array, TISP_ID_dmsc_awb_gain),
	PARAM_RANGE(ccm, TISP_ID_ccm_dp_cfg, TISP_ID_ccm_awb_list),
	PARAM_RANGE(sharpen, TISP_ID_y_sp_out_opt_array, TISP_ID_y_sp_fl_sl_3_array),
	PARAM_RANGE(dpc, TISP_ID_ctr_md_np_array, TISP_ID_ctr_con_par_array),
	PARAM_RANGE(sdns, TISP_ID_sdns_aa_mv_det_opt, TISP_ID_sdns_sp_ud_b_wei_np_array),
	PARAM_RANGE(mdns, TISP_ID_mdns_y_filter_en_array, TISP_ID_mdns_c_sat_nml_stren_array),
	PARAM_RANGE(clm, TISP_ID_clm_h_lut, TISP_ID_clm_lut_shift),
	PARAM_RANGE(defog, TISP_ID_defog_weightlut20, TISP_ID_defog_fpga_para),
	PARAM_RANGE(adr, TISP_ID_adr_para_array, TISP_ID_adr_blp2_list),
	PARAM_RANGE(hldc, TISP_ID_hldc_con_par_array, TISP_ID_hldc_con_par_array),
	PARAM_RANGE(af, TISP_ID_af_zone, TISP_ID_af_weight),
	PARAM_RANGE(bcsh, TISP_ID_bcsh_ccmmatrix_d, TISP_ID_bcsh_clip2),
	PARAM_RANGE(ydns, TISP_ID_ydns_edge_out_array, TISP_ID_ydns_edge_thres_array),
	PARAM_RANGE(gb, TISP_ID_gb_dgain_shift, TISP_ID_gb_blc_min),
	PARAM_RANGE(wdr, TISP_ID_wdr_para_array, TISP_ID_wdr_tool_control_array),
	PARAM_RANGE(rdns, TISP_ID_rdns_out_opt_array, TISP_ID_rdns_sl_par_cfg),
};

static const struct tisp_param_range *param_range_find(u32 id)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(param_ranges); i++) {
		if (id >= param_ranges[i].first && id <= param_ranges[i].last)
			return &param_ranges[i];
	}
	return NULL;
}

/* ------------------------------- messages ------------------------------ */

enum tisp_msg_type {
	TISP_MSG_ARRAY_GET,
	TISP_MSG_ARRAY_SET,
	TISP_MSG_SET,
	TISP_MSG_GET,
};

/* what TISP_MSG_SET and TISP_MSG_GET are about */
enum tisp_msg_id {
	TISP_CTL_AE		= 0,
	TISP_CTL_TOP_BYPASS	= 1,
	TISP_CTL_REG		= 2,
	TISP_CTL_DAY_NIGHT	= 3,
	TISP_CTL_SENSOR		= 4,
	TISP_CTL_WB		= 5,
	TISP_CTL_SATURATION	= 6,
	TISP_CTL_SHARPNESS	= 7,
	TISP_CTL_CONTRAST	= 8,
	TISP_CTL_BRIGHTNESS	= 9,
	TISP_CTL_FCROP		= 10,
	TISP_CTL_AE_MIN_MAX	= 11,
	TISP_CTL_HILIGHT	= 12,
	TISP_CTL_AE_HIST	= 13,
	TISP_CTL_WDR		= 16,
};

struct tisp_msg {
	u32 type;
	u32 id;
	u32 arg[3];
	u32 error;
	u8 data[0];
};

#define TISP_MSG_DATA_MAX	0x10000

static struct tisp_msg *opmsg;		/* the reply */
/* It is freed at a stop, when another program's message may be in the works. */
static DEFINE_MUTEX(opmsg_lock);

/* the reply starts as a copy of the request's header */
static void tisp_msg_reply_header(struct tisp_msg *reply, const struct tisp_msg *msg)
{
	reply->type = msg->type;
	reply->id = msg->id;
	reply->arg[0] = msg->arg[0];
	reply->arg[1] = msg->arg[1];
	reply->arg[2] = msg->arg[2];
}

static void tisp_msg_set(struct tisp_msg *msg)
{
	union {
		struct tisp_ae_ctrls ae;
		struct tisp_wb_attr wb;
		struct tisp_fcrop fcrop;
	} u;
	struct tisp_ae_statis *hist;
	u32 value = msg->arg[0];

	tisp_msg_reply_header(opmsg, msg);
	opmsg->error = 0;

	switch (msg->id) {
	case TISP_CTL_AE:
		memcpy(&u.ae, msg->data, sizeof(u.ae));
		tisp_ae_manual_set(u.ae);
		break;
	case TISP_CTL_AE_MIN_MAX:
		memcpy(&u.ae, msg->data, sizeof(u.ae));
		tisp_ae_min_max_set(u.ae);
		break;
	case TISP_CTL_AE_HIST:
		hist = private_kmalloc(sizeof(*hist), GFP_KERNEL);
		if (!hist) {		/* was not checked */
			opmsg->error = 1;
			break;
		}
		memcpy(hist, msg->data, sizeof(*hist));
		tisp_s_ae_hist(*hist);
		private_kfree(hist);
		break;
	case TISP_CTL_TOP_BYPASS:
		system_reg_write(ISP_TOP_BYPASS, value);
		break;
	case TISP_CTL_REG:
		system_reg_write(value & 0x1ffff, msg->arg[1]);
		break;
	case TISP_CTL_DAY_NIGHT:
		if (value > 1) {
			ISP_ERROR("%s:%d::Cant support this mode!!!\n",
				  "tisp_param_operate_process", __LINE__);
			value = 0;
		}
		tisp_day_or_night_set(value);
		break;
	case TISP_CTL_HILIGHT:
		tisp_s_Hilightdepress(value);
		break;
	case TISP_CTL_WDR:
		tisp_s_wdr_en(value);
		break;
	case TISP_CTL_BRIGHTNESS:
		tisp_set_brightness(value);
		break;
	case TISP_CTL_SATURATION:
		tisp_set_saturation(value);
		break;
	case TISP_CTL_SHARPNESS:
		tisp_set_sharpness(value);
		break;
	case TISP_CTL_CONTRAST:
		tisp_set_contrast(value);
		break;
	case TISP_CTL_WB:
		memcpy(&u.wb, msg->data, sizeof(u.wb));
		tisp_s_wb_attr(u.wb);
		break;
	case TISP_CTL_FCROP:
		memcpy(&u.fcrop, msg->data, sizeof(u.fcrop));
		tisp_s_fcrop_control(u.fcrop);
		break;
	default:
		ISP_ERROR("%s,%d: unsupport msg arraty id\n",
			  "tisp_param_operate_process", __LINE__);
		opmsg->error = 1;
		break;
	}
	netlink_send_msg(opmsg, sizeof(*opmsg));
}

static void tisp_msg_get(struct tisp_msg *msg)
{
	int len = 0;	/* of the reply's data */
	int mode;

	tisp_msg_reply_header(opmsg, msg);
	opmsg->error = 0;

	switch (msg->id) {
	case TISP_CTL_AE:
		len = sizeof(tisp_ae_ctrls);
		memcpy(opmsg->data, &tisp_ae_ctrls, len);
		break;
	case TISP_CTL_AE_HIST:
		/* was read into a buffer, and the reply was the stack after its pointer */
		len = sizeof(struct tisp_ae_statis);
		tisp_g_ae_hist((struct tisp_ae_statis *)opmsg->data);
		break;
	case TISP_CTL_TOP_BYPASS:
		opmsg->arg[0] = system_reg_read(ISP_TOP_BYPASS);
		break;
	case TISP_CTL_WDR:
		tisp_g_wdr_en(&opmsg->arg[1]);
		break;
	case TISP_CTL_REG:
		opmsg->arg[1] = system_reg_read(msg->arg[0] & 0xfffff);
		break;
	case TISP_CTL_DAY_NIGHT:
		mode = tisp_day_or_night_g_ctrl();
		if (mode != 0 && mode != 1) {
			ISP_ERROR("Have no Value\n");
			mode = 0;
		}
		opmsg->arg[1] = mode;
		break;
	case TISP_CTL_HILIGHT:
		opmsg->arg[1] = 0;
		tisp_g_Hilightdepress(&opmsg->arg[1]);
		break;
	case TISP_CTL_SENSOR:
		len = sizeof(sensor_info);
		memcpy(opmsg->data, &sensor_info, len);
		break;
	case TISP_CTL_WB:
		len = sizeof(struct tisp_wb_attr);
		tisp_g_wb_attr((struct tisp_wb_attr *)opmsg->data);
		break;
	default:
		ISP_ERROR("%s,%d: unsupport msg arraty id\n",
			  "tisp_param_operate_process", __LINE__);
		opmsg->error = 1;
		return;		/* no reply */
	}
	netlink_send_msg(opmsg, sizeof(*opmsg) + len);
}

static int param_operate_process(struct tisp_msg *msg, u32 msg_len)
{
	const struct tisp_param_range *range;
	int len = 0;

	if (msg_len < sizeof(*msg))
		return -1;

	switch (msg->type) {
	case TISP_MSG_ARRAY_GET:
	case TISP_MSG_ARRAY_SET:
		range = param_range_find(msg->id);
		if (!range) {
			ISP_ERROR("%s,%d: unsupport msg arraty id\n", "tisp_param_operate_process", __LINE__);
			return -1;
		}
		if (msg->type == TISP_MSG_ARRAY_GET) {
			range->get(msg->id, opmsg->data, &len);
			tisp_msg_reply_header(opmsg, msg);
		} else {
			/* reads the array only for its size: a short message has not all of it */
			range->get(msg->id, opmsg->data, &len);
			if (len > msg_len - sizeof(*msg)) {
				ISP_ERROR("%s,%d: short array\n", "tisp_param_operate_process", __LINE__);
				return -1;
			}
			/* the reply's header stays the last one's */
			len = msg->arg[0];
			range->set(msg->id, msg->data, &len);
			len = 0;
		}
		netlink_send_msg(opmsg, sizeof(*opmsg) + len);
		break;
	case TISP_MSG_SET:
		tisp_msg_set(msg);
		break;
	case TISP_MSG_GET:
		tisp_msg_get(msg);
		break;
	default:
		ISP_ERROR("%s,%d: unsupport msg type\n", "tisp_param_operate_process", __LINE__);
		return -1;
	}
	return 0;
}

int tisp_param_operate_process(struct tisp_msg *msg, u32 msg_len)
{
	int ret = -1;

	private_mutex_lock(&opmsg_lock);
	if (opmsg)
		ret = param_operate_process(msg, msg_len);
	private_mutex_unlock(&opmsg_lock);
	return ret;
}

/* --------------- a module's parameters, one after the other ------------- */

static void par_cfg_get(tisp_array_get get, int first, int last, void *buf, int *total)
{
	int len = 0;
	int id;

	for (id = first; id <= last; id++) {
		get(id, buf, &len);
		buf += len;
		*total += len;
	}
}

static void *par_cfg_set(tisp_array_set set, int first, int last, void *buf)
{
	int len = 0;
	int id;

	for (id = first; id <= last; id++) {
		set(id, buf, &len);
		buf += len;
	}
	return buf;
}

#define PAR_CFG_FUNCS(name, array, first, last)					\
int tisp_##name##_get_par_cfg(void *buf, int *size)				\
{										\
	*size = 0;								\
	par_cfg_get(tisp_##array##_param_array_get, first, last, buf, size);	\
	return 0;								\
}										\
int tisp_##name##_set_par_cfg(void *buf)					\
{										\
	par_cfg_set(tisp_##array##_param_array_set, first, last, buf);		\
	return 0;								\
}

PAR_CFG_FUNCS(blc, gb, TISP_ID_gb_dgain_shift, TISP_ID_gb_blc_min)
PAR_CFG_FUNCS(wdr, wdr, TISP_ID_wdr_para_array, TISP_ID_wdr_tool_control_array)
PAR_CFG_FUNCS(dpc, dpc, TISP_ID_ctr_md_np_array, TISP_ID_ctr_con_par_array)
PAR_CFG_FUNCS(gib, gib, TISP_ID_gib_config_line, TISP_ID_gib_deir_matrix_l)
PAR_CFG_FUNCS(rdns, rdns, TISP_ID_rdns_out_opt_array, TISP_ID_rdns_sl_par_cfg)
PAR_CFG_FUNCS(adr, adr, TISP_ID_adr_para_array, TISP_ID_adr_blp2_list)
PAR_CFG_FUNCS(dmsc, dmsc, TISP_ID_dmsc_uu_np_array, TISP_ID_dmsc_awb_gain)
PAR_CFG_FUNCS(ccm, ccm, TISP_ID_ccm_dp_cfg, TISP_ID_ccm_awb_list)
PAR_CFG_FUNCS(gamma, gamma, TISP_ID_gamma_rgb_lut_saddr, TISP_ID_gamma_rgb_lut_wdr_saddr)
PAR_CFG_FUNCS(defog, defog, TISP_ID_defog_weightlut20, TISP_ID_defog_fpga_para)
PAR_CFG_FUNCS(mdns, mdns, TISP_ID_mdns_y_filter_en_array, TISP_ID_mdns_c_sat_nml_stren_array)
PAR_CFG_FUNCS(ydns, ydns, TISP_ID_ydns_edge_out_array, TISP_ID_ydns_edge_thres_array)
PAR_CFG_FUNCS(bcsh, bcsh, TISP_ID_bcsh_ccmmatrix_d, TISP_ID_bcsh_clip2)
PAR_CFG_FUNCS(clm, clm, TISP_ID_clm_h_lut, TISP_ID_clm_lut_shift)
PAR_CFG_FUNCS(ysp, sharpen, TISP_ID_y_sp_out_opt_array, TISP_ID_y_sp_fl_sl_3_array)
PAR_CFG_FUNCS(sdns, sdns, TISP_ID_sdns_aa_mv_det_opt, TISP_ID_sdns_sp_ud_b_wei_np_array)
PAR_CFG_FUNCS(af, af, TISP_ID_af_zone, TISP_ID_af_weight)
PAR_CFG_FUNCS(hldc, hldc, TISP_ID_hldc_con_par_array, TISP_ID_hldc_con_par_array)
PAR_CFG_FUNCS(ae, ae, TISP_ID_ae_parameter, TISP_ID_ae1_comp_ev_list)
PAR_CFG_FUNCS(awb, awb, TISP_ID_awb_awb_parameter, TISP_ID_awb_ls_w_lut)

/*
 * The shading tables are too big to go with the module's other parameters:
 * they can only be set, one per call.
 */
int tisp_lsc_get_par_cfg(void *buf, int *size)
{
	*size = 0;
	par_cfg_get(tisp_lsc_param_array_get, TISP_ID_lsc_lut_num, TISP_ID_lsc_ct_points, buf, size);
	par_cfg_get(tisp_lsc_param_array_get, TISP_ID_lsc_mesh_str, TISP_ID_lsc_mean_en,
		    buf + *size, size);
	return 0;
}

int tisp_lsc_set_par_cfg(int table, void *buf)
{
	int len = 0;

	switch (table) {
	case 0:
		buf = par_cfg_set(tisp_lsc_param_array_set, TISP_ID_lsc_lut_num, TISP_ID_lsc_ct_points, buf);
		par_cfg_set(tisp_lsc_param_array_set, TISP_ID_lsc_mesh_str, TISP_ID_lsc_mean_en, buf);
		break;
	case 1:
		tisp_lsc_param_array_set(TISP_ID_lsc_a_linear, buf, &len);
		break;
	case 2:
		tisp_lsc_param_array_set(TISP_ID_lsc_t_linear, buf, &len);
		break;
	case 3:
		tisp_lsc_param_array_set(TISP_ID_lsc_d_linear, buf, &len);
		break;
	}
	return 0;
}

/* ------------------------------ /dev/tisp ------------------------------ */

/* The ioctls' argument: a request for one module, and its parameters. */
struct tisp_par {
	u32 id;
	u32 len;
	u32 arg;
	u8 data[20480];
};

enum tisp_par_id {
	TISP_PAR_TOP		= 0,
	TISP_PAR_LSC		= 2,
	TISP_PAR_AWB		= 21,
	TISP_PAR_REG		= 23,
	TISP_PAR_DAY_NIGHT	= 24,
};

#define TISP_IOC_MAGIC		't'
#define TISP_IOC_MAXNR		50
#define TISP_IOC_GET_PAR	_IO(TISP_IOC_MAGIC, 0)
#define TISP_IOC_SET_PAR	_IO(TISP_IOC_MAGIC, 1)
#define TISP_IOC_GET_AE		_IO(TISP_IOC_MAGIC, 3)
#define TISP_IOC_SET_AE		_IO(TISP_IOC_MAGIC, 4)
#define TISP_IOC_GET_AWB	_IO(TISP_IOC_MAGIC, 6)
#define TISP_IOC_SET_AWB	_IO(TISP_IOC_MAGIC, 7)
#define TISP_IOC_VERSION	_IO(TISP_IOC_MAGIC, 8)
#define TISP_IOC_SOC_VERSION	_IO(TISP_IOC_MAGIC, 9)

int tisp_top_param_array_get(void *buf, int *size)
{
	tisp_g_wdr_en(&sensor_info.wdr_en);
	memcpy(buf, &sensor_info, sizeof(sensor_info));
	*size = sizeof(sensor_info);
	return 0;
}

int tisp_get_ae_info(struct tisp_par *par)
{
	par->len = sizeof(tisp_ae_ctrls);
	memcpy(par->data, &tisp_ae_ctrls, sizeof(tisp_ae_ctrls));
	return 0;
}

int tisp_set_ae_info(struct tisp_par *par)
{
	par->len = sizeof(tisp_ae_ctrls);
	memcpy(&tisp_ae_ctrls, par->data, sizeof(tisp_ae_ctrls));
	return 0;
}

int tisp_get_awb_info(struct tisp_par *par)
{
	struct tisp_wb_attr attr;

	tisp_g_wb_attr(&attr);
	par->len = sizeof(attr);
	memcpy(par->data, &attr, sizeof(attr));
	return 0;
}

int tisp_set_awb_info(struct tisp_par *par)
{
	struct tisp_wb_attr attr;

	par->len = sizeof(attr);
	memcpy(&attr, par->data, sizeof(attr));
	tisp_s_wb_attr(attr);
	return 0;
}

/* a register's physical address, then its value */
int tisp_reg_map_get(u32 addr, struct tisp_par *par, int *size)
{
	u32 value = system_reg_read(addr - TISP_REG_BASE);

	memcpy(par->data, &addr, sizeof(addr));
	memcpy(par->data + 4, &value, sizeof(value));
	*size = 8;
	return 0;
}

int tisp_reg_map_set(struct tisp_par *par)
{
	u32 addr, value;

	memcpy(&addr, par->data, sizeof(addr));
	memcpy(&value, par->data + 4, sizeof(value));
	system_reg_write(addr - TISP_REG_BASE, value);
	return 0;
}

int tisp_dn_mode_get(struct tisp_par *par, int *size)
{
	int mode = tisp_day_or_night_g_ctrl();

	if (mode != 0 && mode != 1) {
		ISP_ERROR("Have no Value\n");
		mode = 0;	/* was left uninitialised */
	}
	memcpy(par->data, &mode, sizeof(mode));
	*size = sizeof(mode);
	return 0;
}

int tisp_dn_mode_set(struct tisp_par *par)
{
	u32 mode;

	memcpy(&mode, par->data, sizeof(mode));
	if (mode > 1) {
		ISP_ERROR("%s:%d::Cant support this mode!!!\n", __func__, __LINE__);
		mode = 0;
	}
	return tisp_day_or_night_set(mode);
}

/* by struct tisp_par's id */
#define PAR_FUNCS(name) { tisp_##name##_get_par_cfg, tisp_##name##_set_par_cfg }
static const struct {
	int (*get)(void *buf, int *size);
	int (*set)(void *buf);
} par_funcs[TISP_PAR_AWB + 1] = {
	[TISP_PAR_TOP] = { tisp_top_param_array_get, NULL },
	[1] = PAR_FUNCS(blc),
	[TISP_PAR_LSC] = { tisp_lsc_get_par_cfg, NULL },
	[3] = PAR_FUNCS(wdr),
	[4] = PAR_FUNCS(dpc),
	[5] = PAR_FUNCS(gib),
	[6] = PAR_FUNCS(rdns),
	[7] = PAR_FUNCS(adr),
	[8] = PAR_FUNCS(dmsc),
	[9] = PAR_FUNCS(ccm),
	[10] = PAR_FUNCS(gamma),
	[11] = PAR_FUNCS(defog),
	[12] = PAR_FUNCS(mdns),
	[13] = PAR_FUNCS(ydns),
	[14] = PAR_FUNCS(bcsh),
	[15] = PAR_FUNCS(clm),
	[16] = PAR_FUNCS(ysp),
	[17] = PAR_FUNCS(sdns),
	[18] = PAR_FUNCS(af),
	[19] = PAR_FUNCS(hldc),
	[20] = PAR_FUNCS(ae),
	[TISP_PAR_AWB] = PAR_FUNCS(awb),
};

static void tisp_get_par(struct tisp_par *par)
{
	switch (par->id) {
	case TISP_PAR_REG:
		tisp_reg_map_get(par->arg, par, &par->len);
		break;
	case TISP_PAR_DAY_NIGHT:
		tisp_dn_mode_get(par, &par->len);
		break;
	default:
		if (par->id < ARRAY_SIZE(par_funcs))
			par_funcs[par->id].get(par->data, &par->len);
		break;
	}
}

static long tisp_set_par(struct tisp_par *par)
{
	switch (par->id) {
	case TISP_PAR_LSC:
		tisp_lsc_set_par_cfg(par->arg, par->data);
		break;
	case TISP_PAR_REG:
		tisp_reg_map_set(par);
		break;
	case TISP_PAR_DAY_NIGHT:
		return tisp_dn_mode_set(par);
	default:
		if (par->id < ARRAY_SIZE(par_funcs) && par_funcs[par->id].set)
			par_funcs[par->id].set(par->data);
		else
			ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n",
				  "tisp_set_par_process", __LINE__, par->id);
		break;
	}
	return 0;
}

static void tisp_put_version(struct tisp_par *par, const char *version)
{
	par->len = strlen(version) + 1;
	memcpy(par->data, version, par->len);
}

static long tisp_code_tuning_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct tisp_par *par = filp->private_data;

	if (_IOC_TYPE(cmd) != TISP_IOC_MAGIC) {
		ISP_ERROR("_IOC_TYPE error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}
	if (_IOC_NR(cmd) > TISP_IOC_MAXNR) {
		ISP_ERROR("_IOC_NR error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}

	switch (cmd) {
	case TISP_IOC_GET_PAR:
	case TISP_IOC_VERSION:
	case TISP_IOC_SOC_VERSION:
		if (copy_from_user(par, argp, sizeof(*par)))
			goto err_get;
		break;
	case TISP_IOC_SET_PAR:
		if (copy_from_user(par, argp, sizeof(*par)))
			goto err_get;
		return tisp_set_par(par);
	case TISP_IOC_SET_AE:
	case TISP_IOC_SET_AWB:
		if (copy_from_user(par, argp, sizeof(*par))) {
			ISP_ERROR("%s:%d:set ioctl par copy_to_user error!!!\n", __func__, __LINE__);
			return -EFAULT;
		}
		if (cmd == TISP_IOC_SET_AE)
			tisp_set_ae_info(par);
		else
			tisp_set_awb_info(par);
		return 0;
	case TISP_IOC_GET_AE:
	case TISP_IOC_GET_AWB:
		break;
	default:
		return 0;
	}

	switch (cmd) {
	case TISP_IOC_GET_PAR:
		tisp_get_par(par);
		break;
	case TISP_IOC_GET_AE:
		tisp_get_ae_info(par);
		break;
	case TISP_IOC_GET_AWB:
		tisp_get_awb_info(par);
		break;
	case TISP_IOC_VERSION:
		tisp_put_version(par, "V-20221024");
		break;
	case TISP_IOC_SOC_VERSION:
		tisp_put_version(par, "V-T31-20221024");
		break;
	}
	if (!copy_to_user(argp, par, sizeof(*par)))
		return 0;
err_get:
	ISP_ERROR("get ioctl par copy_to_user error!!!\n");
	return -EFAULT;
}

/*
 * Each open file has its own buffer. (It was one for all: a second open leaked
 * the first one's, and closing either left the other without.)
 */
static int tisp_code_tuning_open(struct inode *inode, struct file *filp)
{
	struct tisp_par *par = private_kmalloc(sizeof(*par), GFP_KERNEL);

	if (!par)
		return -ENOMEM;
	memset(par, 0, sizeof(*par));
	filp->private_data = par;
	return 0;
}

static int tisp_code_tuning_release(struct inode *inode, struct file *filp)
{
	private_kfree(filp->private_data);
	filp->private_data = NULL;
	return 0;
}

struct tisp_poll_value tispPollValue;
wait_queue_head_t dumpQueue;

ssize_t isp_tunning_read(struct file *filp, char __user *buf, size_t count, loff_t *off)
{
	if ((filp->f_flags & O_NONBLOCK) || !tispPollValue.ready)
		return -EAGAIN;
	/* there is one byte to read; what followed it in memory was copied too */
	if (count && (copy_to_user(buf, &tispPollValue.ready, 1) || clear_user(buf + 1, count - 1)))
		return -EFAULT;
	tispPollValue.ready = 0;
	return count;
}

unsigned int isp_tunning_poll(struct file *filp, poll_table *wait)
{
	poll_wait(filp, &dumpQueue, wait);
	return tispPollValue.ready ? POLLIN : 0;
}

struct file_operations tisp_fops = {
	.owner = THIS_MODULE,
	.read = isp_tunning_read,
	.poll = isp_tunning_poll,
	.unlocked_ioctl = tisp_code_tuning_ioctl,
	.open = tisp_code_tuning_open,
	.release = tisp_code_tuning_release,
};

static int major;
static struct cdev tisp_cdev;
static struct class *cls;

int tisp_code_create_tuning_node(void)
{
	dev_t dev;

	if (major) {
		dev = MKDEV(major, 0);
		register_chrdev_region(dev, 1, TISP_DEV_NAME);
	} else {
		alloc_chrdev_region(&dev, 0, 1, TISP_DEV_NAME);
		major = MAJOR(dev);
	}
	cdev_init(&tisp_cdev, &tisp_fops);
	cdev_add(&tisp_cdev, dev, 1);
	cls = class_create(THIS_MODULE, TISP_DEV_NAME);
	device_create(cls, NULL, MKDEV(major, 0), NULL, TISP_DEV_NAME);
	tispPollValue.ready = 0;
	init_waitqueue_head(&dumpQueue);
	return 0;
}

int tisp_code_destroy_tuning_node(void)
{
	dev_t dev = MKDEV(major, 0);

	cdev_del(&tisp_cdev);
	device_destroy(cls, dev);
	class_destroy(cls);
	unregister_chrdev_region(dev, 1);
	major = 0;
	return 0;
}

int tisp_param_operate_init(void)
{
	opmsg = private_kmalloc(sizeof(*opmsg) + TISP_MSG_DATA_MAX, GFP_KERNEL);
	if (!opmsg) {
		ISP_ERROR("%s,%d: private_kmalloc error\n", __func__, __LINE__);
		return -1;
	}
	tisp_netlink_init();
	tisp_netlink_event_set_cb(tisp_param_operate_process);
	tisp_code_create_tuning_node();
	return 0;
}

/*
 * The driver's remove function calls this again after the sensor was turned
 * off, or without any stream before: only undo what was done, once.
 */
int tisp_param_operate_deinit(void)
{
	if (!opmsg)
		return 0;
	private_mutex_lock(&opmsg_lock);
	tisp_netlink_exit();
	private_kfree(opmsg);
	opmsg = NULL;
	private_mutex_unlock(&opmsg_lock);
	tisp_code_destroy_tuning_node();
	return 0;
}
