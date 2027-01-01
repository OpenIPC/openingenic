#ifndef __JZ_AES_H__
#define __JZ_AES_H__

/* The interface of /dev/aes, as in Ingenic's SDK.  T41 has one of its own. */

#define JZAES_IOC_MAGIC  'A'
#define IOCTL_AES_GET_PARA		_IOW(JZAES_IOC_MAGIC, 110, unsigned int)
#ifdef CONFIG_SOC_T41
/* INIT takes the mode, the key and the IV; PROCESSING goes on from there, so that a CBC chain may span several calls. */
#define IOCTL_AES_PROCESSING		_IOW(JZAES_IOC_MAGIC, 111, unsigned int)
#define IOCTL_AES_INIT			_IOW(JZAES_IOC_MAGIC, 112, unsigned int)
#else
/* The CBC chain starts again from the IV in each call, and after every 16 KiB within a call. */
#define IOCTL_AES_START_EN_PROCESSING	_IOW(JZAES_IOC_MAGIC, 111, unsigned int)
#define IOCTL_AES_START_DE_PROCESSING	_IOW(JZAES_IOC_MAGIC, 112, unsigned int)
#endif

typedef enum jz_aes_status {
	JZ_AES_STATUS_PREPARE = 0,
	JZ_AES_STATUS_WORKING,
	JZ_AES_STATUS_DONE,
} JZ_AES_STATUS;

typedef enum IN_UNF_CIPHER_WORK_MODE_E {
#ifdef CONFIG_SOC_T41
	IN_UNF_CIPHER_WORK_MODE_ENC_ECB = 0x0,
	IN_UNF_CIPHER_WORK_MODE_DEC_ECB = 0x1,
	IN_UNF_CIPHER_WORK_MODE_ENC_CBC = 0x2,
	IN_UNF_CIPHER_WORK_MODE_DEC_CBC = 0x3,
	IN_UNF_CIPHER_WORK_MODE_OTHER = 0x4
#else
	IN_UNF_CIPHER_WORK_MODE_ECB = 0x0,
	IN_UNF_CIPHER_WORK_MODE_CBC = 0x1,
	IN_UNF_CIPHER_WORK_MODE_OTHER = 0x2
#endif
} IN_UNF_CIPHER_WORK_MODE;

struct aes_para {
	unsigned int status;
	unsigned int enworkmode;
	unsigned int aeskey[4];
	unsigned int aesiv[4];	/* for CBC */
	unsigned char *src;
	unsigned char *dst;
	unsigned int datalen;	/* a multiple of 16 bytes */
	unsigned int donelen;	/* the length of the processed data */
};

#ifdef __KERNEL__

struct aes_operation {
	struct miscdevice aes_dev;
	struct resource *res;
	void __iomem *iomem;
	struct clk *clk;
	struct device *dev;
	int irq;
	unsigned long opened;
	struct mutex lock;
	struct aes_para para;
	bool ready;			/* T41: IOCTL_AES_INIT was done */
	dma_addr_t src_addr_p;
	unsigned char *src_addr_v;
	dma_addr_t dst_addr_p;
	unsigned char *dst_addr_v;

	struct completion done_comp;
	struct completion key_comp;
};

#define JZ_AES_DMA_DATALEN (16 * 1024)

#define miscdev_to_aesops(mdev) (container_of(mdev, struct aes_operation, aes_dev))

static inline unsigned int aes_reg_read(struct aes_operation *aes, int offset)
{
	return readl(aes->iomem + offset);
}

static inline void aes_reg_write(struct aes_operation *aes, int offset, unsigned int val)
{
	writel(val, aes->iomem + offset);
}

#define AES_ASCR	0x00	/* control */
#define AES_ASSR	0x04	/* status */
#define AES_ASINTM	0x08	/* interrupt mask */
#define AES_ASSA	0x0c	/* DMA source address */
#define AES_ASDA	0x10	/* DMA destination address */
#define AES_ASTC	0x14	/* DMA transfer count, in blocks */
#define AES_ASDI	0x18	/* data input */
#define AES_ASDO	0x1c	/* data output */
#define AES_ASKY	0x20	/* key input */
#define AES_ASIV	0x24	/* IV input */

#define AES_ASCR_BASE	(3 << 28)
#define AES_ASCR_CLR	(1 << 10)	/* clear the key and the IV */
#define AES_ASCR_DMAS	(1 << 9)	/* start the DMA */
#define AES_ASCR_DMAE	(1 << 8)	/* DMA enable */
#define AES_ASCR_CBC	(1 << 5)
#define AES_ASCR_DECE	(1 << 4)	/* decrypt */
#define AES_ASCR_KEYS	(1 << 2)	/* expand the key */
#define AES_ASCR_INIT_IV	(1 << 1)
#define AES_ASCR_EN	(1 << 0)

#define AES_ASSR_DMAD	(1 << 2)	/* DMA done */
#define AES_ASSR_KEYD	(1 << 0)	/* key done */

#endif /* __KERNEL__ */

#endif
