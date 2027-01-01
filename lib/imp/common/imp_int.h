/*
 * Internal structures shared by several modules of the T31 library.
 *
 * Every offset was read from the code of libimp.so 1.1.6 and is checked at compile time below
 * (32-bit builds only) and was compared with the original at run time.  As long as our
 * objects run mixed with the original's, the layouts must stay; afterwards they are ours to change.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef IMP_INT_H
#define IMP_INT_H
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#include <semaphore.h>
#include "imp_t31_116.h"

#define AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)

/* ---------------------------------------------------------------- log (libalog.so) */
int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int type, const char *tag, const char *file, int line, const char *func, const char *fmt, ...);
#define IMP_LOG(level, tag, ...) imp_log_fun(level, IMP_Log_Get_Option(), 2, tag, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOGD(tag, ...) IMP_LOG(3, tag, __VA_ARGS__)
#define LOGI(tag, ...) IMP_LOG(4, tag, __VA_ARGS__)
#define LOGW(tag, ...) IMP_LOG(5, tag, __VA_ARGS__)
#define LOGE(tag, ...) IMP_LOG(6, tag, __VA_ARGS__)

/* ---------------------------------------------------------------- objects and binding */
/* device = one kind of block (IMPDeviceID), group = one instance with outputs, module = the group's
 * thread with its queue.  A frame goes: module thread -> group->update -> notify_observers -> update()
 * of each bound module -> its queue. */
enum { NR_DEVICES = 24, NR_GROUPS = 6, NR_OBSERVERS = 5, NR_OUTPUTS = 3, QUEUE_LEN = 16 };

struct module;
struct group;
struct vbm_frame;

struct device {
	char name[0x20];
	int id;				/* 20 IMPDeviceID: 0 frame source, 1 encoder, 3 IVS, 4 OSD, 6 FB */
	int nr_groups;			/* 24 */
	struct group *group[NR_GROUPS];	/* 28 */
	char priv[];			/* 40 state of the block; size given to alloc_device() */
};
AT(struct device, id, 0x20); AT(struct device, group, 0x28); AT(struct device, priv, 0x40);

struct message { struct vbm_frame *frame; struct message *next; };

struct group {				/* follows its module in memory */
	struct device *device;		/* 00 */
	struct module *module;		/* 04 */
	int id;				/* 08 */
	int nr_outputs;			/* 0c */
	struct vbm_frame *output[NR_OUTPUTS];	/* 10 frame of each output, taken by the observers */
	int (*update)(struct group *, struct vbm_frame *);	/* 1c the block's work, called in the module's thread */
};
SIZE(struct group, 0x20); AT(struct group, output, 0x10); AT(struct group, update, 0x1c);

struct module {
	char name[0x10];		/* 00 also the thread's name */
	struct module *subject;		/* 10 what this module is bound to */
	struct { struct module *module; struct vbm_frame **frame; } observer[NR_OBSERVERS];	/* 14 */
	int nr_observers;		/* 3c */
	int (*add_observer)(struct module *, struct module *, struct vbm_frame **);	/* 40 */
	int (*remove_observer)(struct module *, struct module *);			/* 44 */
	int (*notify_observers)(struct module *);					/* 48 */
	int (*put)(struct module *, struct vbm_frame **);				/* 4c queue a frame */
	int (*process)(struct group *, struct vbm_frame *);				/* 50 */
	void (*done)(struct group *, struct vbm_frame *);				/* 54 optional */
	struct message queue[QUEUE_LEN];	/* 58 ring */
	struct message *wp, *rp;	/* d8 dc */
	int count;			/* e0 */
	sem_t full, empty;		/* e4 f4 */
	pthread_t thread;		/* 104 */
	pthread_mutex_t lock;		/* 108 */
	int busy;			/* 120 */
	int processed;			/* 124 */
	struct group group[];		/* 128 */
};
AT(struct module, subject, 0x10); AT(struct module, observer, 0x14); AT(struct module, nr_observers, 0x3c);
AT(struct module, put, 0x4c); AT(struct module, queue, 0x58); AT(struct module, wp, 0xd8); AT(struct module, count, 0xe0);
AT(struct module, full, 0xe4); AT(struct module, empty, 0xf4); AT(struct module, thread, 0x104); AT(struct module, lock, 0x108);
AT(struct module, busy, 0x120); AT(struct module, group, 0x128);

struct device *alloc_device(const char *name, int priv_size);
void free_device(struct device *);
struct group *create_group(int dev, int grp, const char *name, int (*update)(struct group *, struct vbm_frame *));
int destroy_group(struct group *, int dev);
struct module *get_module(int dev, int grp);
int get_module_location(struct module *, int *dev, int *grp);
int get_module_subject(struct module *, int *dev, int *grp, int *place);
struct module *module_ref(int dev, int grp);
void module_unref(struct module *);
void clear_all_modules(void);
struct module *AllocModule(const char *name, int extra);
void FreeModule(struct module *);
void BindObserverToSubject(struct module *src, struct module *dst, struct vbm_frame **output);
void UnBindObserverFromSubject(struct module *src, struct module *dst);
int flush_module_tree_sync(struct module *);

/* called in this order by IMP_System_Init(): system, FrameSource, IVS, OSD, Encoder, FB; exits in reverse */
struct sys_func { char name[0x20]; int (*init)(void); int (*exit)(void); int r28[2]; };
SIZE(struct sys_func, 0x30);
extern struct sys_func sys_funcs[6];
uint64_t system_gettime(int clock);	/* us; 0 raw, 1 thread, 2 process */
int get_cpu_id(void);

/* ---------------------------------------------------------------- physical memory */
struct imp_alloc {			/* IMPAlloc, 0x94 */
	char name[0x60];		/* 00 set by the caller too */
	char tag[0x20];			/* 60 name given to IMP_Alloc() */
	uint32_t vaddr, paddr, size;	/* 80 84 88 */
	int ref;			/* 8c */
	int extra;			/* 90 */
};
SIZE(struct imp_alloc, 0x94); AT(struct imp_alloc, vaddr, 0x80);
int IMP_Alloc(struct imp_alloc *, int size, const char *name);	/* rounds to 256 bytes */
int IMP_PoolAlloc(int pool, struct imp_alloc *, int size, const char *name);
int IMP_Free(struct imp_alloc *, uint32_t vaddr);
uint32_t IMP_Virt_to_Phys(uint32_t);
uint32_t IMP_Phys_to_Virt(uint32_t);
int IMP_FlushCache(uint32_t vaddr, int size, int dir);
#define RMEM_FLUSH 0xc00c7200u		/* ioctl of /dev/rmem */
struct rmem_flush { uint32_t vaddr, size, dir; };	/* 1 to the device, 2 from it, 3 both */

/* ---------------------------------------------------------------- frames */
struct vbm_frame {			/* begins as IMPFrameInfo */
	int index, pool;		/* 00 */
	int width, height;		/* 08 */
	uint32_t fourcc;		/* 10 IMPPixelFormat inside, V4L2 fourcc in the pool */
	uint32_t size, paddr, vaddr;	/* 14 18 1c */
	int64_t timestamp;		/* 20 us since IMP_System_Init() */
	uint32_t rotated;		/* 28 end of the public part (48 bytes) */
	int r2c[3];
	int ae_zone_valid;		/* 38 */
	int r3c[6];
	void *priv;			/* 54 */
	uint8_t ae_zone[0x384];		/* 58 IMPISPZone, only pool 0 */
	int releases;			/* 3dc */
	int r3e0;
	uint8_t type, r3e5;		/* 3e4 2: not from a pool */
	uint16_t r3e6;			/* 3e6 */
	uint32_t cpu_reg;		/* 3e8 value of ISP register 9888 */
	uint32_t get_ts[2], rel_ts[2];	/* 3ec 3f4 */
	uint8_t r3fc[0x2c];
};
SIZE(struct vbm_frame, 0x428); AT(struct vbm_frame, timestamp, 0x20); AT(struct vbm_frame, ae_zone, 0x58); AT(struct vbm_frame, type, 0x3e4);
AT(struct vbm_frame, rel_ts, 0x3f4);

struct vbm_format { int r0, width, height; uint32_t fourcc; int r10, r14; uint32_t sizeimage; uint8_t r1c[0xb0]; int nr; };
SIZE(struct vbm_format, 0xd0);
struct vbm_ops { int (*get)(struct vbm_frame *, void *priv); int (*release)(struct vbm_frame *, void *priv); };

struct vbm_pool {
	int id;				/* 000 = frame source channel */
	void *priv;			/* 004 for the two functions */
	struct vbm_format fmt;		/* 008 */
	struct imp_alloc mem;		/* 0d8 */
	uint32_t vaddr, paddr;		/* 16c */
	struct vbm_ops ops;		/* 174 */
	int mempool;			/* 17c -1: none */
	struct vbm_frame frame[];	/* 180 */
};
AT(struct vbm_pool, fmt, 8); AT(struct vbm_pool, mem, 0xd8); AT(struct vbm_pool, vaddr, 0x16c); AT(struct vbm_pool, ops, 0x174); AT(struct vbm_pool, frame, 0x180);

struct vbm_volume { struct vbm_frame *frame; uint32_t vaddr, paddr; int ref; pthread_mutex_t lock; };	/* reference count of a frame */
SIZE(struct vbm_volume, 0x28);
enum { NR_POOLS = 6, NR_VOLUMES = 30 };
extern struct vbm_volume g_framevolumes[NR_VOLUMES];

struct vbm_pool **VBMGetInstance(void);
int VBMCreatePool(int id, struct vbm_format *, struct vbm_ops *, void *priv);
int VBMDestroyPool(int id);
int VBMFillPool(int id);
int VBMFlushFrame(int id);
int VBMGetFrame(int id, struct vbm_frame **);
int VBMReleaseFrame(struct vbm_frame *);
int VBMLockFrame(struct vbm_frame *);
int VBMUnLockFrame(struct vbm_frame *);

/* ---------------------------------------------------------------- frame source: /dev/framechan%d */
enum { NR_FS_CHN = 5 };
enum { FS_NONE, FS_CREATED, FS_ENABLED };
struct fs_channel {
	int index;			/* 000 */
	int state;			/* 004 */
	IMPFSChnAttr116 attr;		/* 008 */
	uint8_t fmt[0x70];		/* 058 struct frame_image_format as sent */
	uint8_t fmt_set[0x70];		/* 0c8 as the driver returned it */
	uint8_t r138[0x6c];
	int frame_size;			/* 1a4 */
	pthread_t thread;		/* 1a8 "FS(n)-tick" */
	int fd;				/* 1ac */
	struct group *group;		/* 1b0 */
	int depth;			/* 1b4 frames kept for IMP_FrameSource_GetFrame() */
	uint8_t r1b8[0x130];		/* lists, locks and counters of the frame source alone */
};
SIZE(struct fs_channel, 0x2e8); AT(struct fs_channel, attr, 8); AT(struct fs_channel, frame_size, 0x1a4); AT(struct fs_channel, fd, 0x1ac); AT(struct fs_channel, group, 0x1b0);
struct framesource {			/* device.priv */
	struct device *device;		/* 00 */
	int r4[3];
	int running;			/* 10 */
	int state;			/* 14 */
	struct fs_channel chn[NR_FS_CHN];	/* 18 */
};
AT(struct framesource, chn, 0x18); SIZE(struct framesource, 0x18 + 5 * 0x2e8);

/* ---------------------------------------------------------------- ISP: /dev/tx-isp, /dev/isp-m0 */
struct isp_dev {			/* *gISPdev */
	char path[0x20];		/* 00 */
	int fd;				/* 20 */
	int state;			/* 24 1 open, 2 more when the sensor is enabled */
	IMPSensorInfo sensor;		/* 28 */
	char tuning_path[0x20];		/* 78 */
	int tuning_fd;			/* 98 */
	void *tuning;			/* 9c cached controls, 0x1c bytes */
	int mem_fd;			/* a0 */
	volatile uint32_t *regs;	/* a4 0x13380000, 0x1b000 bytes */
	int tuning_state;		/* a8 2 = on */
	struct imp_alloc *ncu_buf;	/* ac */
	int wdr;			/* b0 */
	struct imp_alloc *wdr_buf;	/* b4 */
	int rb8[10];
};
SIZE(struct isp_dev, 0xe0); AT(struct isp_dev, sensor, 0x28); AT(struct isp_dev, tuning_fd, 0x98); AT(struct isp_dev, wdr_buf, 0xb4);
struct isp_control { uint32_t id; uint32_t value; };			/* 0xc008561c, value or pointer */
struct isp_control_dir { uint32_t get; struct isp_control c; };		/* 0xc00c56c6 */

/* ---------------------------------------------------------------- encoder: channel object */
enum { NR_ENC_CHN = 9 };
struct enc_group { int id; int nr; struct enc_channel *chn[3]; };
struct encoder { struct device *device; struct enc_group group[NR_GROUPS]; };	/* device.priv */
struct enc_channel {
	int index;			/* 000 -1: free */
	struct enc_group *group;	/* 004 */
	void *codec;			/* 008 handle of AL_Codec_Encode_* */
	int src_count, src_size;	/* 00c */
	void *src;			/* 014 src_count x 0x458 */
	uint8_t src_fifo[0x24];		/* 018 */
	pthread_t stream_thread;	/* 03c "ENC(n)-update_frmstrm" */
	sem_t release_sem;		/* 040 */
	pthread_mutex_t release_lock;	/* 050 */
	pthread_t release_thread;	/* 068 */
	uint8_t r06c[0x2c];
	IMPEncoderChnAttr attr;		/* 098 */
	uint8_t registered, r109[3];	/* 108 */
	uint8_t r10c[0x6c];
	sem_t space, ready, poll;	/* 178 188 198 */
	pthread_mutex_t lock;		/* 1a8 */
	pthread_mutex_t api_lock;	/* 1c0 recursive */
	pthread_mutex_t stream_lock;	/* 1d8 */
	pthread_cond_t stream_cond;	/* 1f0 */
	int eventfd;			/* 220 IMP_Encoder_GetFd() */
	int r224;
	uint64_t r228;
	int max_streams;		/* 230 2, JPEG 1 */
	uint32_t stream_size;		/* 234 */
	uint32_t r238[3];
	void *streams;			/* 244 max_streams x 0x188 */
	uint8_t r248[0x58];
	int share_chn;			/* 2a0 */
	uint8_t r2a4[0x64];
};
SIZE(struct enc_channel, 0x308); AT(struct enc_channel, attr, 0x98); AT(struct enc_channel, registered, 0x108); AT(struct enc_channel, space, 0x178);
AT(struct enc_channel, lock, 0x1a8); AT(struct enc_channel, eventfd, 0x220); AT(struct enc_channel, max_streams, 0x230); AT(struct enc_channel, streams, 0x244);
AT(struct enc_channel, share_chn, 0x2a0);

/* interface between avpu/api and the codec below it */
int AL_Codec_Create(void);
int AL_Codec_Encode_SetDefaultParam(void *param);
int AL_Codec_Encode_Create(void **codec, const void *param);
int AL_Codec_Encode_Destroy(void *codec);
int AL_Codec_Encode_GetSrcFrameCntAndSize(void *codec, int *count, int *size);
int AL_Codec_Encode_GetSrcStreamCntAndSize(void *codec, int *count, uint32_t *size);

/* one command record of the encoder core; the core gets the physical address of a chain of them */
#define AVPU_CORE(n) (0x8200u + (n) * 0x200u)	/* core 0 H.264/H.265, core 1 JPEG */
enum {
	AVPU_ID = 0x8004, AVPU_IRQ_MASK = 0x8014, AVPU_IRQ_CLEAR = 0x8018,
	AVPU_CMD_ADDR = 0x1e0, AVPU_CMD_START = 0x1e4, AVPU_RESET = 0x1f0, AVPU_CLOCK = 0x1f4, AVPU_BUSY = 0x1f8,	/* in the core */
};
struct avpu_cmd {
	uint32_t slice[0x20];		/* 00 slice parameters; bit 31 of word 0: last record */
	uint32_t addr[0x20];		/* 20 pictures, references, maps; 30 stream buffer, 31 its size */
	uint32_t status[0x20];		/* 41 bytes written, 43-59 statistics for rate control */
	uint32_t enc2[0x20];		/* 60 more addresses; 79 bytes of the entropy pass */
};
SIZE(struct avpu_cmd, 0x200);

/* ---------------------------------------------------------------- OSD */
enum { NR_RGN = 512, NR_OSD_GRP = 4 };
struct osd_rgn { int handle; IMPOSDRgnAttr attr; int created; int r28; struct osd_rgn *prev, *next; int registered; };
SIZE(struct osd_rgn, 0x38); AT(struct osd_rgn, created, 0x24); AT(struct osd_rgn, prev, 0x2c);
struct osd_grp_rgn { int handle; int registered; IMPOSDGrpRgnAttr attr; int r2c[5]; struct osd_grp_rgn *prev, *next; };
SIZE(struct osd_grp_rgn, 0x48); AT(struct osd_grp_rgn, attr, 8); AT(struct osd_grp_rgn, prev, 0x40);
#endif
