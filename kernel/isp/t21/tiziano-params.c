/*
 * The T21 ISP firmware's tuning interface.
 *
 * A tuning tool reads and writes the parameter arrays of the running
 * firmware over a netlink socket, one array at a time.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/netlink.h>
#include <linux/string.h>
#include <net/sock.h>

#include "include/tx-isp-debug.h"
#include "include/txx-funcs.h"
#include "tiziano-core.h"
#include "tx-isp-core.h"

#define TISP_NETLINK_PROTO	23
#define TISP_NETLINK_PORT	50	/* the tuning tool's port id */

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
	/* the message may come at the moment of a stop, that takes the reply's buffer away */
	tx_isp_entry_lock();
	if (process)
		process(NLMSG_DATA(nlh), nlh->nlmsg_len - NLMSG_HDRLEN);
	tx_isp_entry_unlock();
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
	nlsk = private_netlink_kernel_create(private_get_init_net(), TISP_NETLINK_PROTO, &nlcfg);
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
	PARAM_RANGE(ae, 0, TISP_ID_ae_wm_q),
	PARAM_RANGE(awb, TISP_ID_awb_awb_parameter, TISP_ID_awb_ls_w_lut),
	PARAM_RANGE(gamma, TISP_ID_gamma_rgb_lut_saddr, TISP_ID_gamma_rgb_lut_saddr),
	PARAM_RANGE(gib, TISP_ID_gib_config_line, TISP_ID_gib_deir_matrix_l),
	PARAM_RANGE(lsc, TISP_ID_lsc_lut_num, TISP_ID_lsc_mesh_str),
	PARAM_RANGE(dmsc, TISP_ID_dmsc_uu_np_array, TISP_ID_dmsc_fc_par_array),
	PARAM_RANGE(ccm, TISP_ID_ccm_dp_cfg, TISP_ID_ccm_awb_list),
	PARAM_RANGE(sharpen, TISP_ID_sharpen_uu_np_array, TISP_ID_sharpen_con_par_array),
	PARAM_RANGE(dpc, TISP_ID_ctr_md_np_array, TISP_ID_rdns_con_par_array),
	PARAM_RANGE(sdns, TISP_ID_sdns_top_func_array, TISP_ID_sdns_c_flu_npv_array),
	PARAM_RANGE(mdns, TISP_ID_mdns_top_func_array, TISP_ID_mdsn_c_adj_wcrm_n_array),
	PARAM_RANGE(clm, TISP_ID_clm_h_lut, TISP_ID_clm_lut_shift),
	PARAM_RANGE(defog, TISP_ID_defog_weightlut20, TISP_ID_defog_rgbra_list),
	PARAM_RANGE(adr, TISP_ID_adr_ct_par_array, TISP_ID_adr_blp2_list),
	PARAM_RANGE(hldc, TISP_ID_hldc_con_par_array, TISP_ID_hldc_con_par_array),
	PARAM_RANGE(af, TISP_ID_af_zone, TISP_ID_af_weight),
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
	TISP_CTL_AE,
	TISP_CTL_TOP_BYPASS,
	TISP_CTL_REG,
	TISP_CTL_DAY_NIGHT,
	TISP_CTL_SENSOR,	/* get only */
	TISP_CTL_WB,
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

/* the reply starts as a copy of the request's header */
static void tisp_msg_reply_header(struct tisp_msg *reply, const struct tisp_msg *msg)
{
	reply->type = msg->type;
	reply->id = msg->id;
	reply->arg[0] = msg->arg[0];
	reply->arg[1] = msg->arg[1];
	reply->arg[2] = msg->arg[2];
}

/* All but what the firmware works out: ev, tgain_db and again_db. */
static void tisp_msg_set_ae(const struct tisp_ae_ctrls *ae)
{
	tisp_ae_ctrls.manual = ae->manual;
	tisp_ae_ctrls.again = ae->again;
	tisp_ae_ctrls.dgain = ae->dgain;
	tisp_ae_ctrls.integration_time = ae->integration_time;
	tisp_ae_ctrls.isp_dgain = ae->isp_dgain;
	tisp_ae_ctrls.max_again = ae->max_again;
	tisp_ae_ctrls.max_dgain = ae->max_dgain;
	tisp_ae_ctrls.max_integration_time = ae->max_integration_time;
	tisp_ae_ctrls.max_isp_dgain = ae->max_isp_dgain;
	tisp_ae_ctrls.reserved0 = ae->reserved0;
	tisp_ae_ctrls.integration_time_manual = ae->integration_time_manual;
	tisp_ae_ctrls.again_manual = ae->again_manual;
	tisp_ae_ctrls.isp_dgain_manual = ae->isp_dgain_manual;
}

/* size: of the message's data */
static void tisp_msg_set(struct tisp_msg *msg, u32 size)
{
	struct tisp_wb_attr wb;
	u32 value = msg->arg[0];

	tisp_msg_reply_header(opmsg, msg);
	opmsg->error = 0;

	switch (msg->id) {
	case TISP_CTL_AE:
		if (size < sizeof(struct tisp_ae_ctrls)) {	/* was not checked */
			opmsg->error = 1;
			break;
		}
		tisp_msg_set_ae((const struct tisp_ae_ctrls *)msg->data);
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
		tisp_day_or_night_s_ctrl(value);
		break;
	case TISP_CTL_WB:
		if (size < sizeof(wb)) {	/* was not checked */
			opmsg->error = 1;
			break;
		}
		memcpy(&wb, msg->data, sizeof(wb));
		tisp_s_wb_attr(wb);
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
	case TISP_CTL_TOP_BYPASS:
		opmsg->arg[0] = system_reg_read(ISP_TOP_BYPASS);
		break;
	case TISP_CTL_REG:
		opmsg->arg[1] = system_reg_read(msg->arg[0] & 0x1ffff);
		break;
	case TISP_CTL_DAY_NIGHT:
		mode = tisp_day_or_night_g_ctrl();
		if (mode != 0 && mode != 1) {
			ISP_ERROR("Have no Value\n");
			mode = 0;
		}
		opmsg->arg[1] = mode;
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

int tisp_param_operate_process(struct tisp_msg *msg, u32 msg_len)
{
	const struct tisp_param_range *range;
	int len = 0;

	if (msg_len < sizeof(*msg))
		return -1;
	if (!opmsg)			/* stopped: was not checked */
		return -1;

	switch (msg->type) {
	case TISP_MSG_ARRAY_GET:
	case TISP_MSG_ARRAY_SET:
		range = param_range_find(msg->id);
		if (!range) {
			ISP_ERROR("%s,%d: unsupport msg arraty id\n", __func__, __LINE__);
			return -1;
		}
		if (msg->type == TISP_MSG_ARRAY_GET) {
			range->get(msg->id, opmsg->data, &len);
			tisp_msg_reply_header(opmsg, msg);
		} else {
			/* reads the array only for its size: a short message has not all of it */
			range->get(msg->id, opmsg->data, &len);
			if (len > msg_len - sizeof(*msg)) {
				ISP_ERROR("%s,%d: short array\n", __func__, __LINE__);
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
		tisp_msg_set(msg, msg_len - sizeof(*msg));
		break;
	case TISP_MSG_GET:
		tisp_msg_get(msg);
		break;
	default:
		ISP_ERROR("%s,%d: unsupport msg type\n", __func__, __LINE__);
		return -1;
	}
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
	tisp_netlink_exit();
	private_kfree(opmsg);
	opmsg = NULL;
	return 0;
}
