/* SPDX-License-Identifier: MIT */
/*
 * AES engine. The driver has one buffer of 2 MiB: the first half takes the
 * source, the second the result. Handles only keep parameters.
 */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <sysutils/su_cipher.h>
#include "../common/map.h"
#include "sysutils.h"

#define TAG		"Cipher"
#define AES_DEVICE	"/dev/aes"
#define DES_DEVICE	"/dev/jz-des"

#define DATA_MIN	16
#define DATA_MAX	(1024 * 1024)
#define BUF_SIZE	(2 * DATA_MAX)
#define MAX_HANDLES	16

#define IOCTL_AES_GET_PBUFF		_IO('A', 110)
#define IOCTL_AES_SET_PARA		_IO('A', 111)
#define IOCTL_AES_START_EN_PROCESSING	_IO('A', 112)
#define IOCTL_AES_START_DE_PROCESSING	_IO('A', 113)

/* This module logs its errors as debug messages. */
#define msg(...)	su_log(TAG, IMP_LOG_LEVEL_DEBUG, __VA_ARGS__)

/* The parameters of one handle, in the layout of the driver. */
struct aes_para {
	unsigned int unused;
	unsigned int in_use;
	unsigned int key[4];
	unsigned int iv[4];
	unsigned int src_phys;
	void *src;
	unsigned int dst_phys;
	void *dst;
	unsigned int alg;
	unsigned int bit_width;
	unsigned int work_mode;
	unsigned int key_len;
	unsigned int data_len;
};

/* The original exports the address of the buffer, so we do. */
SU_API void *mem_user_v;

static int aes_fd = -1;
static int mem_fd;
static struct aes_para paras[MAX_HANDLES];
static int handle_count;

/*
 * handle_lock protects all of the above, run_lock the use of the buffer.
 * Take run_lock first.
 */
static pthread_mutex_t handle_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t run_lock = PTHREAD_MUTEX_INITIALIZER;

static int valid_handle(int handle)
{
	return handle >= 0 && handle < MAX_HANDLES;
}

/* func is the caller, for the log. */
static int init_aes(const char *func)
{
	unsigned int phys = 0;
	const char *error;
	char *map;
	int i;

	aes_fd = open(AES_DEVICE, O_RDONLY);
	if (aes_fd < 0) {
		su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG, "open() error !\n");
		return INIT_FAILED;
	}

	error = "ioctl :IOCTL_AES_GET_PBUFF error!\n";
	if (ioctl(aes_fd, IOCTL_AES_GET_PBUFF, &phys))
		goto close_aes;

	/* O_DSYNC (O_SYNC to the original's C library): not cached. */
	error = "open /dev/mem failed.\n";
	mem_fd = open("/dev/mem", O_RDWR | O_DSYNC);
	if (mem_fd < 0)
		goto close_aes;

	error = "mmap failed.\n";	/* not checked in the original */
	map = map_file(BUF_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mem_fd,
		       phys & 0x1fffffff);
	if (map == MAP_FAILED)
		goto close_mem;

	for (i = 0; i < MAX_HANDLES; i++) {
		paras[i].src_phys = phys;
		paras[i].src = map;
		paras[i].dst_phys = phys + DATA_MAX;
		paras[i].dst = map + DATA_MAX;
	}
	mem_user_v = map;
	return 0;

	/* The original keeps what it has, and a second try fails for ever. */
close_mem:
	close(mem_fd);
close_aes:
	su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG, "%s", error);
	close(aes_fd);
	aes_fd = -1;
	return INIT_FAILED;
}

SU_API int SU_CIPHER_Init(void)
{
	int ret;

	pthread_mutex_lock(&handle_lock);
	if (aes_fd >= 0) {
		msg("you have already init cipher before!\n");
		ret = REINIT;
	} else {
		ret = init_aes(__func__);
	}
	pthread_mutex_unlock(&handle_lock);

	return ret;
}

SU_API int SU_CIPHER_Exit(void)
{
	int ret = 0;

	pthread_mutex_lock(&run_lock);
	pthread_mutex_lock(&handle_lock);
	if (aes_fd < 0) {
		msg("you aren't init cipher before!\n");
		ret = UNINIT;
	} else if (handle_count) {
		msg("Cipher module are uesd to other module now!\n");
		ret = EXIT_ERR;
	} else {
		close(aes_fd);
		close(mem_fd);
		/*
		 * The original keeps the number of the closed file: a new
		 * SU_CIPHER_Init() fails, and other calls use whatever file
		 * has that number by then.
		 */
		aes_fd = -1;
		munmap(mem_user_v, BUF_SIZE);
		mem_user_v = NULL;
	}
	pthread_mutex_unlock(&handle_lock);
	pthread_mutex_unlock(&run_lock);

	return ret;
}

/*
 * Here and below the original returns with the lock held after an error, so
 * that the next call hangs.
 */
SU_API int SU_CIPHER_CreateHandle(void)
{
	int ret = FAILED_GETHANDLE;
	int i;

	pthread_mutex_lock(&handle_lock);
	if (aes_fd < 0) {
		msg("%s not open,CreateHandle error\n", AES_DEVICE);
	} else {
		for (i = 0; i < MAX_HANDLES && paras[i].in_use; i++)
			;
		if (i < MAX_HANDLES) {	/* not checked in the original */
			paras[i].in_use = 1;
			handle_count++;
			ret = i;
		}
	}
	pthread_mutex_unlock(&handle_lock);

	return ret;
}

SU_API int SU_CIPHER_DestroyHandle(int fd)
{
	int ret = FAILED_DESHANDLE;

	pthread_mutex_lock(&handle_lock);
	/* The original counts a handle twice when it is destroyed twice. */
	if (!valid_handle(fd) || !paras[fd].in_use) {
		msg("There is no handle need destroy!\n");
	} else {
		paras[fd].in_use = 0;
		handle_count--;
		ret = 0;
	}
	pthread_mutex_unlock(&handle_lock);

	return ret;
}

SU_API int SU_CIPHER_ConfigHandle(int hCipher, IN_UNF_CIPHER_CTRL *Ctrl)
{
	struct aes_para *para;

	if (!Ctrl) {
		su_log_as("SU_CIPHER_Setpara", TAG, IMP_LOG_LEVEL_DEBUG,
			  "para is NULL, set para error!\n");
		return SET_PARA_FAILED;
	}
	if (!valid_handle(hCipher))
		return INVALID_PARA;

	para = &paras[hCipher];
	pthread_mutex_lock(&handle_lock);
	memcpy(para->key, Ctrl->key, sizeof(para->key));
	memcpy(para->iv, Ctrl->IV, sizeof(para->iv));
	para->alg = Ctrl->enAlg;
	para->bit_width = Ctrl->enBitWidth;
	para->work_mode = Ctrl->enWorkMode;
	para->key_len = Ctrl->enKeyLen;
	para->data_len = Ctrl->enDataLen;
	pthread_mutex_unlock(&handle_lock);

	return 0;
}

static int run_aes(const char *func, int handle, unsigned int cmd,
		   const char *cmd_name, const void *src, void *dst,
		   unsigned int len)
{
	struct aes_para *para;
	int ret = 0;

	if (len < DATA_MIN || len > DATA_MAX) {
		su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG,
			  "dataLen is not suitable, 16 <= dataLen <= 1024*1024\n");
		return SET_DATALEN_ERR;
	}
	if (!valid_handle(handle))
		return INVALID_PARA;

	para = &paras[handle];
	pthread_mutex_lock(&run_lock);

	pthread_mutex_lock(&handle_lock);
	para->data_len = len;
	if (ioctl(aes_fd, IOCTL_AES_SET_PARA, para)) {
		su_log_as("SU_CIPHER_ConfigPara", TAG, IMP_LOG_LEVEL_DEBUG,
			  "ioctl :IOCTL_AES_SET_PARA error!\n");
		ret = SET_PARA_FAILED;
	}
	pthread_mutex_unlock(&handle_lock);

	if (!ret) {
		memcpy(para->src, src, len);
		if (ioctl(aes_fd, cmd, 0)) {
			su_log_as(func, TAG, IMP_LOG_LEVEL_DEBUG,
				  "ioctl :%s error!\n", cmd_name);
			ret = FAILURE;
		} else {
			memcpy(dst, para->dst, len);
		}
	}

	pthread_mutex_unlock(&run_lock);
	return ret;
}

SU_API int SU_CIPHER_Encrypt(int hCipher, unsigned int *srcAddr,
			     unsigned int *dstAddr, unsigned int dataLen)
{
	return run_aes(__func__, hCipher, IOCTL_AES_START_EN_PROCESSING,
		       "IOCTL_AES_START_EN_PROCESSING",
		       srcAddr, dstAddr, dataLen);
}

SU_API int SU_CIPHER_Decrypt(int hCipher, unsigned int *srcAddr,
			     unsigned int *dstAddr, unsigned int dataLen)
{
	return run_aes(__func__, hCipher, IOCTL_AES_START_DE_PROCESSING,
		       "IOCTL_AES_START_DE_PROCESSING",
		       srcAddr, dstAddr, dataLen);
}

#if defined(SOC_T40) || defined(SOC_T41)

static int des_fd = -1;
static pthread_mutex_t des_lock = PTHREAD_MUTEX_INITIALIZER;

SU_API int SU_CIPHER_DES_Init(void)
{
	int ret = 0;

	pthread_mutex_lock(&des_lock);
	if (des_fd >= 0) {
		msg("you have already init cipher des before!\n");
		ret = REINIT;
	} else {
		des_fd = open(DES_DEVICE, O_RDONLY);
		if (des_fd < 0) {
			msg("open %s error !\n", DES_DEVICE);
			ret = INIT_FAILED;
		}
	}
	pthread_mutex_unlock(&des_lock);

	return ret;
}

SU_API int SU_CIPHER_DES_Exit(void)
{
	int ret = 0;

	pthread_mutex_lock(&des_lock);
	if (des_fd < 0) {
		msg("you aren't init cipher des before!\n");
		ret = UNINIT;
	} else {
		close(des_fd);
		des_fd = -1;	/* see SU_CIPHER_Exit() */
	}
	pthread_mutex_unlock(&des_lock);

	return ret;
}

/*
 * The driver runs the tests. It returns 0 for a failed one, so that an error
 * of ioctl() itself also counts as passed. Stops at the first failure.
 */
SU_API int SU_CIPHER_DES_Test(void)
{
	static const struct {
		unsigned int cmd;
		const char *name;
	} tests[] = {
		{ _IO('B', 115), "DES_EBC_CPU_EN" },
		{ _IO('B', 116), "DES_EBC_CPU_DE" },
		{ _IO('B', 117), "DES_CBC_CPU_EN" },
		{ _IO('B', 118), "DES_CBC_CPU_DE" },
		{ _IO('B', 123), "DES_EBC_CPU_EN_TDES" },
		{ _IO('B', 124), "DES_EBC_CPU_DE_TDES" },
		{ _IO('B', 125), "DES_CBC_CPU_EN_TDES" },
		{ _IO('B', 126), "DES_CBC_CPU_DE_TDES" },
		{ _IO('B', 119), "DES_EBC_DMA_EN" },
		{ _IO('B', 120), "DES_EBC_DMA_DE" },
		{ _IO('B', 121), "DES_CBC_DMA_EN" },
		{ _IO('B', 122), "DES_CBC_DMA_DE" },
		{ _IO('B', 127), "DES_EBC_DMA_EN_TDES" },
		{ _IO('B', 128), "DES_EBC_DMA_DE_TDES" },
		{ _IO('B', 129), "DES_CBC_DMA_EN_TDES" },
		{ _IO('B', 130), "DES_CBC_DMA_DE_TDES" },
	};
	size_t i;

	for (i = 0; i < ARRAY_SIZE(tests); i++) {
		int ok = ioctl(des_fd, tests[i].cmd, 0);

		printf("%s %s!\n", tests[i].name, ok ? "pass" : "failed");
		if (!ok)
			return -1;
	}
	return 0;
}

#endif
