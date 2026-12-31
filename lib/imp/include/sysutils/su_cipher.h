/* SPDX-License-Identifier: MIT */
/*
 * AES engine, and on T40 and T41 the self-test of the DES driver.
 * T31 has none of these functions.
 */
#ifndef __SU_CIPHER_H__
#define __SU_CIPHER_H__

#ifdef __cplusplus
extern "C" {
#endif

typedef enum IN_UNF_CIPHER_ALG_E {
	IN_UNF_CIPHER_ALG_AES = 0x0,
	IN_UNF_CIPHER_ALG_DES = 0x1
} IN_UNF_CIPHER_ALG;

typedef enum IN_UNF_CIPHER_WORK_MODE_E {
	IN_UNF_CIPHER_WORK_MODE_ECB = 0x0,
	IN_UNF_CIPHER_WORK_MODE_CBC = 0x1,
	IN_UNF_CIPHER_WORK_MODE_OTHER = 0x2
} IN_UNF_CIPHER_WORK_MODE;

typedef enum IN_UNF_CIPHER_KEY_LENGTH_E {
	IN_UNF_CIPHER_KEY_AES_128BIT = 0x0,
} IN_UNF_CIPHER_KEY_LENGTH;

typedef enum IN_UNF_CIPHER_BIT_WIDTH_E {
	IN_UNF_CIPHER_BIT_WIDTH_128BIT = 0x0,
} IN_UNF_CIPHER_BIT_WIDTH;

typedef struct IN_UNF_CIPHER_CTRL_S {
	unsigned int key[4];
	unsigned int IV[4];			/* for CBC */
	unsigned int enDataLen;			/* bytes */
	IN_UNF_CIPHER_ALG enAlg;
	IN_UNF_CIPHER_BIT_WIDTH enBitWidth;
	IN_UNF_CIPHER_WORK_MODE enWorkMode;
	IN_UNF_CIPHER_KEY_LENGTH enKeyLen;
} IN_UNF_CIPHER_CTRL;

/* Error codes */
#define REINIT			-10	/* already initialized */
#define INIT_FAILED		-11	/* cannot open or map the device */
#define FAILED_GETHANDLE	-12	/* no handle to give */
#define INVALID_PARA		-13	/* no such handle */
#define SET_PARA_FAILED		-14	/* the driver refused the parameters */
#define FAILURE			-15	/* the operation failed */
#define SET_DATALEN_ERR		-16	/* bad data length */
#define EXIT_ERR		-17	/* handles are still in use */
#define UNINIT			-18	/* not initialized */
#define FAILED_DESHANDLE	-19	/* no handle to destroy */

/* All functions return 0 or an error code, unless stated otherwise. */

int SU_CIPHER_Init(void);
int SU_CIPHER_Exit(void);	/* destroy all handles first */

/* Returns a handle (0 or above), or an error code. */
int SU_CIPHER_CreateHandle(void);
int SU_CIPHER_DestroyHandle(int fd);
int SU_CIPHER_ConfigHandle(int hCipher, IN_UNF_CIPHER_CTRL *Ctrl);

/* dataLen: 16 bytes to 1 MiB, in steps of the block size. */
int SU_CIPHER_Encrypt(int hCipher, unsigned int *srcAddr,
		      unsigned int *dstAddr, unsigned int dataLen);
int SU_CIPHER_Decrypt(int hCipher, unsigned int *srcAddr,
		      unsigned int *dstAddr, unsigned int dataLen);

/* T40 and T41 only. The test prints its results, and returns -1 on failure. */
int SU_CIPHER_DES_Init(void);
int SU_CIPHER_DES_Exit(void);
int SU_CIPHER_DES_Test(void);

#ifdef __cplusplus
}
#endif

#endif /* __SU_CIPHER_H__ */
