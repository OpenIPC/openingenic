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
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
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
 * The last array of each block. Some blocks take new values over only when
 * this one is written. Exposure, white balance and shading are not here: they
 * take every array at once.
 */
static const int block_first_last[][2] = {
	{ TISP_ID_gib_config_line, TISP_ID_gib_deir_matrix_l },
	{ TISP_ID_dmsc_uu_np_array, TISP_ID_dmsc_awb_gain },
	{ TISP_ID_ccm_dp_cfg, TISP_ID_ccm_awb_list },
	{ TISP_ID_y_sp_out_opt_array, TISP_ID_y_sp_fl_sl_3_array },
	{ TISP_ID_ctr_md_np_array, TISP_ID_ctr_con_par_array },
	{ TISP_ID_sdns_aa_mv_det_opt, TISP_ID_sdns_sp_ud_b_wei_np_array },
	{ TISP_ID_mdns_y_filter_en_array, TISP_ID_mdns_c_sat_nml_stren_array },
	{ TISP_ID_clm_h_lut, TISP_ID_clm_lut_shift },
	{ TISP_ID_defog_weightlut20, TISP_ID_defog_fpga_para },
	{ TISP_ID_adr_para_array, TISP_ID_adr_blp2_list },
	{ TISP_ID_bcsh_ccmmatrix_d, TISP_ID_bcsh_clip2 },
	{ TISP_ID_ydns_edge_out_array, TISP_ID_ydns_edge_thres_array },
	{ TISP_ID_gb_dgain_shift, TISP_ID_gb_blc_min },
	{ TISP_ID_rdns_out_opt_array, TISP_ID_rdns_sl_par_cfg },
};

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
			bits = (bits & ~(1u << (start + i))) | (v[i] & 1) << (start + i);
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
	for (i = 0; i < sizeof(block_first_last) / sizeof(block_first_last[0]); i++) {
		int last = block_first_last[i][1];

		if (id >= block_first_last[i][0] && id < last && live_get(last, &m))
			live_write(last, &m);
	}
}

/* --------------------------------- text --------------------------------- */

/* "name" or "name[3]" */
static int find_param(const char *arg, u32 *start)
{
	size_t len = strcspn(arg, "[");
	char *end;
	int id;

	*start = 0;
	for (id = 0; id < TISP_PARAM_NUM; id++)
		if (strlen(params[id].name) == len && !strncmp(params[id].name, arg, len))
			break;
	if (id == TISP_PARAM_NUM)
		fail("there is no %s, see \"isptune list\"", arg);
	if (arg[len]) {
		*start = strtoul(arg + len + 1, &end, 10);
		if (end == arg + len + 1 || strcmp(end, "]") || *start >= params[id].count)
			fail("bad index: %s", arg);
	}
	return id;
}

static u32 parse_values(int id, u32 start, char **words, int n, u32 *v)
{
	unsigned long long max = params[id].size == 1 ? 0xff : params[id].size == 2 ? 0xffff : 0xffffffff;
	long long x;
	char *end;
	int i;

	if (n < 1 || start + n > params[id].count)
		fail("wrong number of values for %s", params[id].name);
	for (i = 0; i < n; i++) {
		errno = 0;
		x = strtoll(words[i], &end, 0);
		/* some arrays hold negative numbers, in 32 bits */
		if (errno || end == words[i] || *end || x < (params[id].size == 4 ? INT32_MIN : 0) ||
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

/* Each line: day|night name[start] value... */
static int read_changes(const char *path, change_fn fn, void *ctx)
{
	static char line[LINE_MAX_LEN], *words[MAX_COUNT + 3];
	static u32 v[MAX_COUNT];
	FILE *f = fopen(path, "r");
	int n, id, lines = 0;
	u32 start;
	char *w;

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "#\r\n")] = 0;
		for (n = 0, w = strtok(line, " \t"); w && n < MAX_COUNT + 3; w = strtok(NULL, " \t"))
			words[n++] = w;
		if (!n)
			continue;
		if (n < 3 || (strcmp(words[0], "day") && strcmp(words[0], "night")))
			fail("%s: a line is not \"day|night name value...\"", path);
		id = find_param(words[1], &start);
		n = parse_values(id, start, words + 2, n - 2, v);
		fn(!strcmp(words[0], "night"), id, start, v, n, ctx);
		lines++;
	}
	fclose(f);
	return lines;
}

/* The driver keeps the black level in other units than the file. */
static int is_black_level(int id)
{
	return id >= TISP_ID_gb_blc_r && id <= TISP_ID_gb_blc_ir;
}

static void note_change(int night, int id, u32 start, const u32 *v, u32 n)
{
	FILE *f = fopen(CHANGES, "a");
	u32 i;

	if (!f)
		die(CHANGES);
	fprintf(f, "%s %s[%u]", night ? "night" : "day", params[id].name, start);
	for (i = 0; i < n; i++)
		fprintf(f, " %u", v[i]);
	fputc('\n', f);
	if (fclose(f))
		die(CHANGES);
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
	char tmp[256];
	int fd;

	snprintf(tmp, sizeof(tmp), "%s.new", path);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		die(tmp);
	if (fchmod(fd, 0644) || write(fd, data, len) != (ssize_t)len || fsync(fd) || close(fd)) {
		int e = errno;

		unlink(tmp);
		errno = e ? e : ENOSPC;
		die(tmp);
	}
	if (rename(tmp, path))
		die(path);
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
	if (is_black_level(id)) {
		fprintf(stderr, "isptune: %s left as it is\n", params[id].name);
		return;
	}
	note_change(night, id, start, v, n);
	if (night == *(int *)ctx)
		live_set(id, start, v, n);
}

static void apply_file(int night, int id, u32 start, const u32 *v, u32 n, void *ctx)
{
	struct tisp_tuning *sets = ctx;

	pack(&params[id], (u8 *)&sets[night] + params[id].offset, v, start, n);
}

static void cmd_save(const char *path)
{
	struct file_header *h;
	char orig[256];
	struct stat st;
	int n;

	h = read_tuning(path);
	snprintf(orig, sizeof(orig), "%s.orig", path);
	if (stat("/rom", &st) && stat(orig, &st))	/* OpenIPC has the original in /rom */
		write_file(orig, h, FILE_SIZE);
	n = read_changes(CHANGES, apply_file, h + 1);
	if (n <= 0) {
		errno = 0;
		fail("%s", "nothing was changed, so there is nothing to save");
	}
	h->crc = file_crc((u32 *)(h + 1), h->len);
	write_file(path, h, FILE_SIZE);
	printf("%d changes saved to %s\n", n, path);
}

static void cmd_reset(void)
{
	const struct tisp_tuning *sets = (void *)(read_tuning(tuning_path()) + 1);
	static struct msg m;
	int night = night_get();

	/* the driver loads the whole set again, as when day and night change */
	m.type = CTL_SET;
	m.id = CTL_DAY_NIGHT;
	m.arg[0] = night;
	nl_call(&m, 0);
	/* the switches of whole blocks are a register */
	live_set(TISP_ID_top_bypass, 0, sets[night].top_bypass, 32);
	unlink(CHANGES);
}

static void cmd_diff(const char *a, const char *b)
{
	struct tisp_tuning *x = (void *)(read_tuning(a) + 1), *y = (void *)(read_tuning(b) + 1);
	int night, id;

	for (night = 0; night < 2; night++)
		for (id = 0; id < TISP_PARAM_NUM; id++) {
			const u8 *from = (u8 *)&x[night] + params[id].offset;
			const u8 *to = (u8 *)&y[night] + params[id].offset;

			if (!memcmp(from, to, params[id].size * params[id].count))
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
	     "  isptune changes               what was changed since the last reset\n"
	     "  isptune load FILE             make the changes of such a list\n"
	     "  isptune reset                 drop the changes that were not saved\n"
	     "  isptune save [FILE.bin]       put the changes into the tuning file\n"
	     "  isptune diff A.bin B.bin      the changes that make file A into file B\n"
	     "\n"
	     "A change goes to the set in use, day or night. The list is in " CHANGES ".");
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
		if (is_black_level(id))
			fail("%s is not for changing: it has other units here than in the file", params[id].name);
		night = night_get();
		live_set(id, start, v, n);
		note_change(night, id, start, v, n);
	} else if (!strcmp(cmd, "changes") && argc == 2) {
		f = fopen(CHANGES, "r");
		while (f && (c = getc(f)) != EOF)
			putchar(c);
	} else if (!strcmp(cmd, "load") && argc == 3) {
		if (!strcmp(argv[2], CHANGES))
			fail("%s is the list itself: copy it first", argv[2]);
		night = night_get();
		if (read_changes(argv[2], apply_live, &night) < 0)
			die(argv[2]);
	} else if (!strcmp(cmd, "reset") && argc == 2) {
		cmd_reset();
	} else if (!strcmp(cmd, "save") && argc <= 3) {
		cmd_save(argc == 3 ? argv[2] : tuning_path());
	} else if (!strcmp(cmd, "diff") && argc == 4) {
		cmd_diff(argv[2], argv[3]);
	} else {
		usage();
	}
	return 0;
}
