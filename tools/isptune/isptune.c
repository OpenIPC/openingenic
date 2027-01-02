// SPDX-License-Identifier: GPL-2.0
/*
 * isptune: change the picture tuning of a running T31 camera, and keep it.
 *
 * The ISP driver takes its tuning from /etc/sensor/<sensor>-t31.bin: two sets
 * of the arrays in tiziano-tparams.h, for day and for night. It also lets a
 * program read and write the arrays in use, over a netlink socket, while the
 * video runs. Every change made here is shown at once and noted in a text
 * file; "save" puts the noted changes into the tuning file.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <limits.h>
#include <linux/netlink.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* <linux/types.h> has no such names for programs */
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#include "../../kernel/isp/t31/tiziano-tparams.h"

#define CHANGES		"/tmp/isptune.txt"
#define NL_PROTO	23
#define NL_PORT		50	/* the driver answers to this port only */
#define MAX_COUNT	2048
#define LINE_MAX_LEN	(MAX_COUNT * 11 + 128)

enum { ARRAY_GET, ARRAY_SET, CTL_SET, CTL_GET };
enum { CTL_TOP_BYPASS = 1, CTL_DAY_NIGHT = 3 };

struct msg {
	u32 type, id, arg[3], error;
	u8 data[MAX_COUNT * 4];
};
#define MSG_HEAD	offsetof(struct msg, data)

struct file_header {
	char version[8], flag[8];
	u32 len, crc;
};
#define FILE_SIZE	(sizeof(struct file_header) + 2 * sizeof(struct tisp_tuning))

struct param {
	const char *name;
	u32 size, count, offset;
};

static const struct param params[TISP_PARAM_NUM] = {
#define P(type, name, count, full) \
	{ #name, sizeof(type), count, offsetof(struct tisp_tuning, name) },
	TISP_TUNING_PARAMS(P)
#undef P
};

/*
 * Some blocks take new values over only when one certain array is written,
 * mostly their last. Exposure, white balance and shading are not here: they
 * take every array at once.
 */
static const struct { int first, last, trigger; } blocks[] = {
#define BLOCK(first, last, trigger) { TISP_ID_##first, TISP_ID_##last, TISP_ID_##trigger }
	BLOCK(gib_config_line, gib_deir_matrix_l, gib_deir_matrix_l),
	BLOCK(dmsc_uu_np_array, dmsc_awb_gain, dmsc_awb_gain),
	BLOCK(ccm_dp_cfg, ccm_awb_list, ccm_awb_list),
	BLOCK(y_sp_out_opt_array, y_sp_fl_sl_3_array, y_sp_fl_sl_3_array),
	BLOCK(ctr_md_np_array, ctr_con_par_array, ctr_con_par_array),
	BLOCK(sdns_aa_mv_det_opt, sdns_sp_ud_b_wei_np_array, sdns_sp_ud_b_wei_np_array),
	BLOCK(mdns_y_filter_en_array, mdns_c_sat_nml_stren_array, mdns_ref_wei_byps_array),
	BLOCK(clm_h_lut, clm_lut_shift, clm_lut_shift),
	BLOCK(defog_weightlut20, defog_fpga_para, defog_fpga_para),
	BLOCK(adr_para_array, adr_blp2_list, adr_blp2_list),
	BLOCK(bcsh_ccmmatrix_d, bcsh_clip2, bcsh_clip2),
	BLOCK(ydns_edge_out_array, ydns_edge_thres_array, ydns_edge_thres_array),
	BLOCK(gb_dgain_shift, gb_blc_min, gb_blc_min),
	BLOCK(wdr_para_array, wdr_tool_control_array, wdr_tool_control_array),
	BLOCK(rdns_out_opt_array, rdns_sl_par_cfg, rdns_sl_par_cfg),
#undef BLOCK
};

/* The switches the driver sets itself, for linear or for WDR mode. */
#define BYPASS_DRIVER	0x7e88000bu

static int nl = -1;

static void die(const char *what)
{
	fprintf(stderr, "isptune: %s%s%s\n", what, errno ? ": " : "", errno ? strerror(errno) : "");
	exit(1);
}

static void fail(const char *fmt, const char *arg)
{
	fprintf(stderr, "isptune: ");
	fprintf(stderr, fmt, arg);
	fputc('\n', stderr);
	exit(1);
}

/* ------------------------------ the driver ------------------------------ */

static void nl_open(void)
{
	struct sockaddr_nl me = { .nl_family = AF_NETLINK, .nl_pid = NL_PORT };
	struct timeval timeout = { 2, 0 };

	if (nl >= 0)
		return;
	nl = socket(AF_NETLINK, SOCK_RAW, NL_PROTO);
	if (nl < 0)
		die("no tuning interface (is this a T31, with the video running?)");
	if (bind(nl, (struct sockaddr *)&me, sizeof(me)))
		die("another tuning program is running");
	setsockopt(nl, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
}

/* Send m with len bytes of data; the answer replaces it. Returns its data's length. */
static int nl_call(struct msg *m, int len)
{
	static union {
		struct nlmsghdr h;
		u8 raw[NLMSG_SPACE(sizeof(struct msg))];
	} buf;
	struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };
	int n;

	nl_open();
	memset(&buf.h, 0, sizeof(buf.h));
	buf.h.nlmsg_len = NLMSG_LENGTH(MSG_HEAD + len);
	buf.h.nlmsg_pid = NL_PORT;
	memcpy(NLMSG_DATA(&buf.h), m, MSG_HEAD + len);
	if (sendto(nl, &buf, buf.h.nlmsg_len, 0, (struct sockaddr *)&kernel, sizeof(kernel)) < 0)
		die("the driver took no message (is the video running?)");
	n = recv(nl, &buf, sizeof(buf), 0);
	if (n < 0)
		die("the driver did not answer");
	n -= NLMSG_HDRLEN;
	if (n < (int)MSG_HEAD)
		fail("%s", "short answer from the driver");
	if (n > (int)sizeof(*m))
		n = sizeof(*m);
	memcpy(m, NLMSG_DATA(&buf.h), n);
	return n - MSG_HEAD;
}

static u32 bypass_get(void)
{
	static struct msg m;

	m.type = CTL_GET;
	m.id = CTL_TOP_BYPASS;
	nl_call(&m, 0);
	return m.arg[0];
}

static int night_get(void)
{
	static struct msg m;

	m.type = CTL_GET;
	m.id = CTL_DAY_NIGHT;
	nl_call(&m, 0);
	return m.arg[1] == 1;
}

static void unpack(const struct param *p, const void *raw, u32 *v)
{
	u32 i;

	for (i = 0; i < p->count; i++)
		v[i] = p->size == 1 ? ((const u8 *)raw)[i] :
		       p->size == 2 ? ((const u16 *)raw)[i] : ((const u32 *)raw)[i];
}

static void pack(const struct param *p, void *raw, const u32 *v, u32 start, u32 n)
{
	u32 i;

	for (i = 0; i < n; i++) {
		if (p->size == 1)
			((u8 *)raw)[start + i] = v[i];
		else if (p->size == 2)
			((u16 *)raw)[start + i] = v[i];
		else
			((u32 *)raw)[start + i] = v[i];
	}
}

/* An array as the driver has it now, in m->data. Returns 0 if it can't be read. */
static int live_get(int id, struct msg *m)
{
	const struct param *p = &params[id];
	u32 bits, i;

	memset(m, 0, MSG_HEAD);
	if (id == TISP_ID_top_bypass) {
		bits = bypass_get();
		for (i = 0; i < 32; i++)
			((u32 *)m->data)[i] = bits >> i & 1;
		return 1;
	}
	m->type = ARRAY_GET;
	m->id = id;
	/* the 8 and 16 bit arrays come with padding */
	return nl_call(m, 0) >= (int)(p->size * p->count);
}

static void live_write(int id, struct msg *m)
{
	u32 len = params[id].size * params[id].count;

	m->type = ARRAY_SET;
	m->id = id;
	m->arg[0] = len;
	nl_call(m, len);
}

static void live_set(int id, u32 start, const u32 *v, u32 n)
{
	static struct msg m;
	u32 bits, i;

	if (id == TISP_ID_top_bypass) {
		bits = bypass_get();
		for (i = 0; i < n; i++)
			if (!(BYPASS_DRIVER >> (start + i) & 1))
				bits = (bits & ~(1u << (start + i))) | v[i] << (start + i);
		memset(&m, 0, MSG_HEAD);
		m.type = CTL_SET;
		m.id = CTL_TOP_BYPASS;
		m.arg[0] = bits;
		nl_call(&m, 0);
		return;
	}
	if (!live_get(id, &m))
		fail("%s can't be changed while the camera runs", params[id].name);
	pack(&params[id], m.data, v, start, n);
	live_write(id, &m);
	for (i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++)
		if (id >= blocks[i].first && id <= blocks[i].last && id != blocks[i].trigger &&
		    live_get(blocks[i].trigger, &m))
			live_write(blocks[i].trigger, &m);
}

/* A camera's third set, for a custom mode, is not told apart from day and night. */
static void check_mode(void)
{
	char line[128];
	FILE *f = fopen("/proc/jz/isp/isp-m0", "r");

	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, "ISP Custom Mode", 15) && strstr(line, "Enable"))
			fail("%s", "the ISP is in custom mode: only day and night can be changed");
	if (f)
		fclose(f);
}

/* A change to the set in use; it must not land in the other one. */
static void live_change(int night, int id, u32 start, const u32 *v, u32 n)
{
	if (night_get() == night) {
		live_set(id, start, v, n);
		if (night_get() == night)
			return;
	}
	fail("%s", "the camera switched between day and night: use \"isptune reset\" and try again");
}

static int measured(int id)
{
	switch (id) {
	case TISP_ID_ae_result:
	case TISP_ID_ae_stat:
	case TISP_ID_ae_wm_q:
	case TISP_ID_ae_comp_ev_list:
	case TISP_ID_ae_comp_at_list:
	case TISP_ID_awb_mf_para:
	case TISP_ID_awb_ct:
	case TISP_ID_awb_ct_last:
		return 1;
	}
	return 0;
}

/* Why an array is not for changing, or NULL. */
static const char *fixed(int id)
{
	static int memopt = -1;
	FILE *f;

	if (measured(id))
		return "measured by the camera";
	switch (id) {
	case TISP_ID_mdns_ass_enable_array:
	case TISP_ID_mdns_sta_group_num_array:
	case TISP_ID_mdns_psn_enable_array:
	case TISP_ID_mdns_bgm_enable_array:
	case TISP_ID_mdns_y_con_thres_array:
		if (memopt < 0) {
			memopt = 0;
			f = fopen("/sys/module/tx_isp_t31/parameters/isp_memopt", "r");
			if (f && fscanf(f, "%d", &memopt) != 1)
				memopt = 0;
			if (f)
				fclose(f);
		}
		return memopt == 1 ? "fixed by the driver, which saves memory here (isp_memopt)" : NULL;
	}
	if (id >= TISP_ID_gb_blc_r && id <= TISP_ID_gb_blc_min)
		return "the black level, in other units here than in the file";
	return NULL;
}

/* --------------------------------- text --------------------------------- */

/* "name" or "name[3]" */
static int find_param(const char *arg, u32 *start)
{
	size_t len = strcspn(arg, "[");
	unsigned long index;
	char *end;
	int id;

	*start = 0;
	for (id = 0; id < TISP_PARAM_NUM; id++)
		if (strlen(params[id].name) == len && !strncmp(params[id].name, arg, len))
			break;
	if (id == TISP_PARAM_NUM)
		fail("there is no %s, see \"isptune list\"", arg);
	if (arg[len]) {
		index = strtoul(arg + len + 1, &end, 10);
		if (!isdigit((unsigned char)arg[len + 1]) || strcmp(end, "]") || index >= params[id].count)
			fail("bad index: %s", arg);
		*start = index;
	}
	return id;
}

static u32 parse_values(int id, u32 start, char **words, int n, u32 *v)
{
	unsigned long long max = id == TISP_ID_top_bypass ? 1 : params[id].size == 1 ? 0xff : params[id].size == 2 ? 0xffff : 0xffffffff;
	long long x;
	char *end;
	int i;

	if (n < 1 || start + n > params[id].count)
		fail("wrong number of values for %s", params[id].name);
	for (i = 0; i < n; i++) {
		errno = 0;
		x = strtoll(words[i], &end, 0);
		/* some arrays hold negative numbers, in 32 bits */
		if (errno || end == words[i] || *end || x < (params[id].size == 4 && max > 1 ? INT32_MIN : 0) ||
		    (x > 0 && (unsigned long long)x > max)) {
			errno = 0;
			fail("bad value: %s", words[i]);
		}
		v[i] = (u32)x;
	}
	return n;
}

static void print_values(FILE *f, int id, const void *raw)
{
	static u32 v[MAX_COUNT];
	u32 i;

	unpack(&params[id], raw, v);
	for (i = 0; i < params[id].count; i++)
		fprintf(f, " %u", v[i]);
	fputc('\n', f);
}

/* ------------------------------ the changes ------------------------------ */

typedef void (*change_fn)(int night, int id, u32 start, const u32 *v, u32 n, void *ctx);

/* Each line up to end: day|night name[start] value... Without fn they are only checked. */
static int read_changes(FILE *f, const char *path, long end, change_fn fn, void *ctx)
{
	static char line[LINE_MAX_LEN], *words[MAX_COUNT + 3];
	static u32 v[MAX_COUNT];
	int n, id, lines = 0;
	u32 start;
	char *w;

	rewind(f);
	while ((end < 0 || ftell(f) < end) && fgets(line, sizeof(line), f)) {
		if (!strchr(line, '\n') && !feof(f))
			fail("%s: a line is too long", path);
		line[strcspn(line, "#\r\n")] = 0;
		for (n = 0, w = strtok(line, " \t"); w && n < MAX_COUNT + 3; w = strtok(NULL, " \t"))
			words[n++] = w;
		if (!n)
			continue;
		if (n < 3 || (strcmp(words[0], "day") && strcmp(words[0], "night")))
			fail("%s: a line is not \"day|night name value...\"", path);
		id = find_param(words[1], &start);
		n = parse_values(id, start, words + 2, n - 2, v);
		if (fn)
			fn(!strcmp(words[0], "night"), id, start, v, n, ctx);
		lines++;
	}
	if (ferror(f))
		die(path);
	return lines;
}

/* The list of changes, or NULL if there is none. /tmp is everybody's, so it must be ours. */
static FILE *changes_open(int create)
{
	int fd = open(CHANGES, O_RDWR | O_APPEND | O_NOFOLLOW | (create ? O_CREAT : 0), 0600);
	struct stat st;
	FILE *f;

	if (fd < 0 && errno == ENOENT && !create)
		return NULL;
	if (fd < 0 || fstat(fd, &st))
		die(CHANGES);
	if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_mode & 022) {
		errno = 0;
		fail("%s is not this user's own file", CHANGES);
	}
	f = fdopen(fd, "a+");
	if (!f)
		die(CHANGES);
	return f;
}

static void note_change(int night, int id, u32 start, const u32 *v, u32 n)
{
	FILE *f = changes_open(1);
	u32 i;

	fprintf(f, "%s %s[%u]", night ? "night" : "day", params[id].name, start);
	for (i = 0; i < n; i++)
		fprintf(f, " %u", v[i]);
	fputc('\n', f);
	if (fclose(f))
		die(CHANGES);
}

/* After a save: the changes up to here are in the file. */
#define SAVED	"# saved to "

static void note_saved(const char *path)
{
	FILE *f = changes_open(1);

	fprintf(f, SAVED "%s\n", path);
	if (fclose(f))
		die(CHANGES);
}

/* Where the changes end that are in this file. */
static long saved_end(FILE *f, const char *path)
{
	static char line[LINE_MAX_LEN];
	long end = 0;

	rewind(f);
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		if (!strncmp(line, SAVED, strlen(SAVED)) && !strcmp(line + strlen(SAVED), path))
			end = ftell(f);
	}
	if (ferror(f))
		die(CHANGES);
	return end;
}

/* ---------------------------- the tuning file ---------------------------- */

static u32 file_crc(const u32 *data, u32 len)
{
	static const u32 table[8] = {
		0x00000000, 0x77073096, 0xee0e612c, 0x990951ba,
		0x076dc419, 0x706af48f, 0xe963a535, 0x9e6495a3,
	};
	u32 crc = 0;

	for (len /= 4; len; len--, data++)
		crc ^= *data ^ table[(crc ^ *data) & 7];
	return crc;
}

static const char *tuning_path(void)
{
	static char path[128];
	const char *name;
	glob_t g;

	if (glob("/sys/module/sensor_*_t31", 0, NULL, &g) || g.gl_pathc != 1)
		fail("%s", "can't tell the sensor: give the tuning file's path");
	name = strstr(g.gl_pathv[0], "sensor_") + 7;
	snprintf(path, sizeof(path), "/etc/sensor/%.*s-t31.bin", (int)strlen(name) - 4, name);
	globfree(&g);
	return path;
}

static struct file_header *read_tuning(const char *path)
{
	struct file_header *h = malloc(FILE_SIZE + 1);
	FILE *f = fopen(path, "rb");

	if (!f || !h)
		die(path);
	if (fread(h, 1, FILE_SIZE + 1, f) != FILE_SIZE || memcmp(h->version, "2.10", 5) ||
	    strncmp(h->flag, "header0", sizeof(h->flag)) ||
	    h->len != FILE_SIZE - sizeof(*h) || h->crc != file_crc((u32 *)(h + 1), h->len)) {
		errno = 0;
		fail("%s is not a good T31 tuning file", path);
	}
	fclose(f);
	return h;
}

/* A file is replaced in one step, so a power cut leaves the old or the new one. */
static void write_file(const char *path, const void *data, size_t len)
{
	char tmp[PATH_MAX], dir[PATH_MAX], *slash;
	int fd;

	if (snprintf(tmp, sizeof(tmp), "%s.new", path) >= (int)sizeof(tmp))
		fail("%s: the path is too long", path);
	unlink(tmp);	/* what an earlier try left */
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
	if (fd < 0)
		die(tmp);
	errno = 0;
	if (fchmod(fd, 0644) || write(fd, data, len) != (ssize_t)len || fsync(fd) || close(fd)) {
		int e = errno;

		unlink(tmp);
		errno = e ? e : ENOSPC;
		die(tmp);
	}
	if (rename(tmp, path))
		die(path);
	/* the new name must be on the flash too */
	strcpy(dir, path);
	slash = strrchr(dir, '/');
	if (slash)
		slash[1] = 0;
	else
		strcpy(dir, ".");
	fd = open(dir, O_RDONLY | O_DIRECTORY);
	if (fd < 0 || (fsync(fd) && errno != EINVAL))
		die(dir);
	close(fd);
}

/* -------------------------------- commands ------------------------------- */

static void cmd_list(const char *pattern)
{
	static struct msg m;
	int id;

	for (id = 0; id < TISP_PARAM_NUM; id++) {
		if (pattern && fnmatch(pattern, params[id].name, 0))
			continue;
		printf("%s", params[id].name);
		if (!pattern)
			printf(" (%u)\n", params[id].count);
		else if (live_get(id, &m))
			print_values(stdout, id, m.data);
		else
			printf(" (only in the file)\n");
	}
}

static void apply_live(int night, int id, u32 start, const u32 *v, u32 n, void *ctx)
{
	const char *why = fixed(id);

	if (why) {
		fprintf(stderr, "isptune: %s %s left as it is: %s\n", night ? "night" : "day",
			params[id].name, why);
		return;
	}
	if (night == *(int *)ctx)
		live_change(night, id, start, v, n);
	note_change(night, id, start, v, n);
}

static void apply_file(int night, int id, u32 start, const u32 *v, u32 n, void *ctx)
{
	struct tisp_tuning *sets = ctx;

	pack(&params[id], (u8 *)&sets[night] + params[id].offset, v, start, n);
}

static void cmd_load(const char *path)
{
	FILE *f = fopen(path, "r"), *list;
	struct stat a, b;
	int night;

	if (!f || fstat(fileno(f), &a))
		die(path);
	list = changes_open(0);
	if (list && !fstat(fileno(list), &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino)
		fail("%s is the list itself: copy it first", path);
	if (list)
		fclose(list);
	read_changes(f, path, -1, NULL, NULL);
	check_mode();
	night = night_get();
	read_changes(f, path, -1, apply_live, &night);
	fclose(f);
}

static void cmd_save(const char *path)
{
	struct file_header *h;
	char orig[PATH_MAX];
	struct stat st;
	FILE *f;
	int n;

	h = read_tuning(path);
	f = changes_open(0);
	n = f ? read_changes(f, CHANGES, -1, apply_file, h + 1) : 0;
	if (!n) {
		errno = 0;
		fail("%s", "nothing was changed, so there is nothing to save");
	}
	fclose(f);
	if (stat("/rom", &st)) {	/* OpenIPC has the original in /rom */
		if (snprintf(orig, sizeof(orig), "%s.orig", path) >= (int)sizeof(orig))
			fail("%s: the path is too long", path);
		if (stat(orig, &st))
			write_file(orig, read_tuning(path), FILE_SIZE);
	}
	h->crc = file_crc((u32 *)(h + 1), h->len);
	write_file(path, h, FILE_SIZE);
	note_saved(path);
	printf("%d changes saved to %s\n", n, path);
}

struct saved_sets {
	const struct tisp_tuning *sets;
	int night;
};

/* A saved change again, with what the file has now. */
static void apply_saved(int night, int id, u32 start, const u32 *v, u32 n, void *ctx)
{
	static u32 now[MAX_COUNT];
	struct saved_sets *s = ctx;

	(void)v;
	if (night != s->night)
		return;
	unpack(&params[id], (const u8 *)&s->sets[night] + params[id].offset, now);
	live_change(night, id, start, now + start, n);
}

static void cmd_reset(const char *path)
{
	static struct msg m;
	struct saved_sets s;
	FILE *f = changes_open(0);
	long end;

	check_mode();
	/* the driver loads the whole set again, as when day and night change */
	s.night = night_get();
	m.type = CTL_SET;
	m.id = CTL_DAY_NIGHT;
	m.arg[0] = s.night;
	nl_call(&m, 0);
	if (!f)
		return;
	/* it has the file as it was at the start, without what was saved since */
	end = saved_end(f, path ? path : tuning_path());
	if (end) {
		s.sets = (void *)(read_tuning(path ? path : tuning_path()) + 1);
		read_changes(f, CHANGES, end, apply_saved, &s);
	}
	if (ftruncate(fileno(f), end))
		die(CHANGES);
	fclose(f);
}

static void cmd_diff(const char *a, const char *b)
{
	struct tisp_tuning *x = (void *)(read_tuning(a) + 1), *y = (void *)(read_tuning(b) + 1);
	int night, id;

	for (night = 0; night < 2; night++)
		for (id = 0; id < TISP_PARAM_NUM; id++) {
			const u8 *from = (u8 *)&x[night] + params[id].offset;
			const u8 *to = (u8 *)&y[night] + params[id].offset;

			if (!memcmp(from, to, params[id].size * params[id].count) || measured(id))
				continue;
			printf("%s %s", night ? "night" : "day", params[id].name);
			print_values(stdout, id, to);
		}
}

static void usage(void)
{
	puts("isptune: the picture tuning of a T31 camera, while its video runs\n"
	     "\n"
	     "  isptune list [PATTERN]        all arrays, or the matching ones with values\n"
	     "  isptune set NAME VALUE...     change an array from its first value on\n"
	     "  isptune set NAME[3] VALUE...  change it from value 3 on (the first is 0)\n"
	     "  isptune changes               what was changed\n"
	     "  isptune load FILE             make the changes of such a list\n"
	     "  isptune reset [FILE.bin]      drop the changes that were not saved\n"
	     "  isptune save [FILE.bin]       put the changes into the tuning file\n"
	     "  isptune diff A.bin B.bin      the changes that make file A into file B\n"
	     "\n"
	     "A change goes to the set in use, day or night. The list is in " CHANGES ".\n"
	     "FILE.bin is for a camera whose tuning file is not /etc/sensor/<sensor>-t31.bin.");
	exit(1);
}

int main(int argc, char **argv)
{
	static u32 v[MAX_COUNT];
	const char *cmd = argc > 1 ? argv[1] : "";
	int night, id, c;
	u32 start, n;
	FILE *f;

	if (!strcmp(cmd, "list") && argc <= 3) {
		cmd_list(argv[2]);
	} else if (!strcmp(cmd, "set") && argc >= 4) {
		id = find_param(argv[2], &start);
		n = parse_values(id, start, argv + 3, argc - 3, v);
		if (fixed(id)) {
			fprintf(stderr, "isptune: %s is not for changing: %s\n", params[id].name, fixed(id));
			return 1;
		}
		if (id == TISP_ID_top_bypass && n == 1 && BYPASS_DRIVER >> start & 1)
			fail("%s is set by the driver", argv[2]);
		check_mode();
		night = night_get();
		live_change(night, id, start, v, n);
		note_change(night, id, start, v, n);
	} else if (!strcmp(cmd, "changes") && argc == 2) {
		f = changes_open(0);
		while (f && (c = getc(f)) != EOF)
			putchar(c);
	} else if (!strcmp(cmd, "load") && argc == 3) {
		cmd_load(argv[2]);
	} else if (!strcmp(cmd, "reset") && argc <= 3) {
		cmd_reset(argc == 3 ? argv[2] : NULL);
	} else if (!strcmp(cmd, "save") && argc <= 3) {
		cmd_save(argc == 3 ? argv[2] : tuning_path());
	} else if (!strcmp(cmd, "diff") && argc == 4) {
		cmd_diff(argv[2], argv[3]);
	} else {
		usage();
	}
	return 0;
}
