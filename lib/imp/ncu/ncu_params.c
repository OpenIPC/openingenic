// SPDX-License-Identifier: MIT
/*
 * T10, T20, T30: the values for the noise reduction in the T20's encoder,
 * read from /etc/sensor/<sensor>_nd.bin and adjusted to the gain of the sensor.
 */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../include/imp/imp_log.h"

#include "ncu_params.h"

#define LOG(level, func, ...) \
	imp_log_fun(level, IMP_Log_Get_Option(), IMP_LOG_OUT_SERVER, "NCU", \
		    __FILE__, __LINE__, func, __VA_ARGS__)
#define ERR(...) LOG(IMP_LOG_LEVEL_ERROR, __func__, __VA_ARGS__)

#define FILE_MAX	4096
#define NR(a)		(sizeof(a) / sizeof((a)[0]))

struct field {
	uint16_t number, offset;
	const char *name;
};

static const struct field fields[] = {
#define FIELD(number, name) { number, offsetof(struct ncu_params, name), #name },
#include "ncu_fields.h"
#undef FIELD
};

#define THRESHOLD_FIELD	113

/* a value that each level has and that ends in one of the fields above */
static const struct {
	uint16_t number, step, level, result;
	const char *name;
} level_fields[] = {
#define LEVEL(number, step, name, result) \
	{ number, step, offsetof(struct ncu_level, name), offsetof(struct ncu_params, result), #name }
	LEVEL(121, 11, ncu_tdns_min_thres, ncu_tdns_min_thres),
	LEVEL(122, 11, ncu_tdns_strength, ncu_tdns_strength),
	LEVEL(123, 11, ncu_tdns_peak_adjust, ncu_tdns_peak_adjust),
	LEVEL(124, 11, ncu_psn_incr_stre_max, ncu_psn_incr_stre_max),
	LEVEL(125, 11, ncu_sdns_hv_thres, ncu_sdns_hv_thres),
	LEVEL(126, 11, ncu_sdns_mv_thres, ncu_sdns_mv_thres),
	LEVEL(127, 11, ncu_sdns_smo_mo_min_thres, ncu_sdns_smo_mo_min_thres),
	LEVEL(128, 11, ncu_sdns_tex_mo_min_thres, ncu_sdns_tex_mo_min_thres),
	LEVEL(1101, 4, ncu_sdns_hv_thres_ds, ncu_sdns_hv_thres_ds),
	LEVEL(1102, 4, ncu_sdns_mv_thres_ds, ncu_sdns_mv_thres_ds),
	LEVEL(1103, 4, ncu_sdns_smo_mo_min_thres_ds, ncu_sdns_smo_mo_min_thres_ds),
	LEVEL(1104, 4, ncu_sdns_tex_mo_min_thres_ds, ncu_sdns_tex_mo_min_thres_ds),
	LEVEL(130, 11, blur_diff_thres, blur_diff_thres),
	LEVEL(131, 11, diff_num_thres, diff_num_thres),
	LEVEL(1016, 1, pixel_blur_diff_thres, pixel_blur_diff_thres),
#undef LEVEL
};

/* all of them have to be in the file */
#define NR_FIELDS	(NR(fields) + NCU_LEVELS + NR(level_fields) * NCU_LEVELS)
_Static_assert(sizeof(struct ncu_params) == 12 + NR_FIELDS * 4, "a field is missing");

static struct ncu_params *params;
static uint32_t last_gain;

static int32_t *at(const void *base, size_t offset)
{
	return (int32_t *)((char *)base + offset);
}

static int32_t *find_field(struct ncu_params *p, uint32_t number)
{
	size_t i, k;

	for (i = 0; i < NR(fields); i++)
		if (fields[i].number == number)
			return at(p, fields[i].offset);
	if (number - THRESHOLD_FIELD < NCU_LEVELS)
		return &p->gain_threshold[number - THRESHOLD_FIELD];
	for (i = 0; i < NR(level_fields); i++)
		for (k = 0; k < NCU_LEVELS; k++)
			if (level_fields[i].number + k * level_fields[i].step == number)
				return at(&p->level[k], level_fields[i].level);
	return NULL;
}

/* a number of up to max bytes, 7 bits in each; only the low 32 bits count */
static const uint8_t *get_varint(const uint8_t *p, const uint8_t *end, int max, uint32_t *value)
{
	int i;

	*value = 0;
	for (i = 0; i < max && p < end; i++, p++) {
		if (i < 5)
			*value |= (uint32_t)(*p & 0x7f) << 7 * i;
		if (!(*p & 0x80))
			return p + 1;
	}
	return NULL;
}

static int parse(struct ncu_params *out, const uint8_t *p, const uint8_t *end)
{
	uint8_t seen[sizeof(*out) / 4] = { 0 };
	size_t found = 0;
	uint32_t key, value;
	int32_t *field;

	memset(out, 0, sizeof(*out));
	while (p < end) {
		p = get_varint(p, end, 5, &key);
		if (!p)
			return -1;
		field = find_field(out, key >> 3);
		switch (key & 7) {
		case 0:
			p = get_varint(p, end, 10, &value);
			if (!p)
				return -1;
			if (!field)
				continue;
			*field = value;
			found += !seen[field - (int32_t *)out]++;
			continue;
		case 1:
			value = 8;
			break;
		case 2:
			p = get_varint(p, end, 5, &value);
			if (!p)
				return -1;
			break;
		case 5:
			value = 4;
			break;
		default:
			return -1;
		}
		if (field || value > (size_t)(end - p))
			return -1;
		p += value;
	}
	return found == NR_FIELDS ? 0 : -1;
}

static void dump(const struct ncu_params *p)
{
	static const char func[] = "dump_ncu_params";
	size_t i, k;

	for (i = 0; i < NR(fields); i++)
		LOG(IMP_LOG_LEVEL_INFO, func, "%s = %d\n", fields[i].name, *at(p, fields[i].offset));
	for (k = 0; k < NCU_LEVELS; k++)
		LOG(IMP_LOG_LEVEL_INFO, func, "gain_threshold_%d = %d\n", (int)k, p->gain_threshold[k]);
	for (k = 0; k < NCU_LEVELS; k++)
		for (i = 0; i < NR(level_fields); i++)
			LOG(IMP_LOG_LEVEL_INFO, func, "%s_%d = %d\n", level_fields[i].name, (int)k,
			    *at(&p->level[k], level_fields[i].level));
}

static int load_ncu_params_from_file(int fd, struct ncu_params *out)
{
	uint8_t *buf = malloc(FILE_MAX);
	ssize_t n;
	int ret = -1;

	if (!buf) {
		ERR("malloc tmp buf failed:%s", strerror(errno));
		return -1;
	}
	n = read(fd, buf, FILE_MAX);
	if (n < 1) {
		ERR("read nd.bin failed:%s", strerror(errno));
	} else if (parse(out, buf, buf + n)) {
		LOG(IMP_LOG_LEVEL_ERROR, "load_ncu_params_from_buffer", "unpack nd params failed");
		ERR("load nd.bin failed");
	} else {
		if (out->dump_params)
			dump(out);
		ret = 0;
	}
	free(buf);
	return ret;
}

const struct ncu_params *get_ncu_params(void)
{
	return params;
}

int init_ncu_params(const char *sensor)
{
	struct ncu_params *p;
	char path[64];
	int fd, ret;

	if (params) {
		ERR("ncu params already init");
		return 0;
	}
	/* the original opens what is on the stack */
	if (!sensor)
		return -1;
	LOG(IMP_LOG_LEVEL_INFO, __func__, "NCU Debug mode:%d", 0);
	p = malloc(sizeof(*p));
	if (!p) {
		ERR("Failed to malloc NCUParams:%s", strerror(errno));
		return -1;
	}
	snprintf(path, sizeof(path), "/etc/sensor/%s_nd.bin", sensor);
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		ERR("open %s failed: %s", path, strerror(errno));
		goto fail;
	}
	ret = load_ncu_params_from_file(fd, p);
	close(fd);
	if (ret) {
		ERR("load param failed");
		goto fail;
	}
	/* last: another thread may ask for them */
	__atomic_store_n(&params, p, __ATOMIC_RELEASE);
	return 0;
fail:
	/* the original keeps the memory, and the next call finds "already init" */
	free(p);
	return -1;
}

/* the value for a gain between two levels, on a line; as unsigned as in the original */
static uint32_t between(uint32_t gain, uint32_t gain0, uint32_t gain1, uint32_t v0, uint32_t v1)
{
	return (gain * v1 + gain1 * v0 - gain * v0 - gain0 * v1) / (gain1 - gain0);
}

static void set_level(struct ncu_params *p, uint32_t gain)
{
	const uint32_t *threshold = (const uint32_t *)p->gain_threshold;
	size_t i, k;

	for (k = 0; k < NCU_LEVELS && gain > threshold[k]; k++)
		;
	/* a last threshold of 0: nothing is said about gains above the others */
	if (k == NCU_LEVELS && !threshold[NCU_LEVELS - 1])
		return;
	for (i = 0; i < NR(level_fields); i++) {
		int32_t *result = at(p, level_fields[i].result);
		size_t v = level_fields[i].level;

		if (k == 0)
			*result = *at(&p->level[0], v);
		else if (k == NCU_LEVELS)
			*result = *at(&p->level[k - 1], v);
		else
			*result = between(gain, threshold[k - 1], threshold[k],
					  *at(&p->level[k - 1], v), *at(&p->level[k], v));
	}
}

static void log_values(const struct ncu_params *p, uint32_t gain)
{
	static const char func[] = "refresh_ncu_params";
	size_t i;

#define SHOW(...) LOG(IMP_LOG_LEVEL_DEBUG, func, __VA_ARGS__)
	SHOW("###############");
	SHOW("current total gain = %d", gain);
	for (i = 0; i < NR(level_fields); i++)
		SHOW("%s = %d", level_fields[i].name, *at(p, level_fields[i].result));
	SHOW("--------------");
	SHOW("ncu_psn_number  = %d", p->ncu_psn_number);
	SHOW("ncu_psn_incr_stre  = %d", p->ncu_psn_incr_stre);
	SHOW("ncu_psn_stre_max  = %d", p->ncu_psn_stre_max);
	SHOW("block_h_size =  %d", p->block_h_size);
	SHOW("block_w_size  = %d", p->block_w_size);
	SHOW("block_h_size_ds  = %d", p->block_h_size_ds);
	SHOW("block_w_size_ds  = %d", p->block_w_size_ds);
	SHOW("skip_h_size_ds  = %d", p->skip_h_size_ds);
	SHOW("skip_w_size_ds  = %d", p->skip_w_size_ds);
	SHOW("blur_radius_size  = %d", p->blur_radius_size);
	SHOW("blur_radius_size_ds  = %d", p->blur_radius_size_ds);
	SHOW("blur_diff_thres_change_ds  = %d", p->blur_diff_thres_change_ds);
#undef SHOW
}

int refresh_ncu_params(uint32_t gain)
{
	struct ncu_params *p = __atomic_load_n(&params, __ATOMIC_ACQUIRE);

	if (!p)
		return -1;
	if (gain == last_gain)
		return 0;
	set_level(p, gain);
	if (p->dump_params)
		log_values(p, gain);
	last_gain = gain;
	return 0;
}
