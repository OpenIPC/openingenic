#ifndef __JZ_HASH_H__
#define __JZ_HASH_H__

/* The interface of /dev/hash, as in Ingenic's SDK. */

#define JZHASH_IOC_MAGIC	'H'
#define IOCTL_HASH_GET_PARA	_IOW(JZHASH_IOC_MAGIC, 110, unsigned int)
#define IOCTL_HASH_MD5		_IOW(JZHASH_IOC_MAGIC, 111, unsigned int)
#define IOCTL_HASH_SHA1		_IOW(JZHASH_IOC_MAGIC, 112, unsigned int)
#define IOCTL_HASH_SHA224	_IOW(JZHASH_IOC_MAGIC, 113, unsigned int)
#define IOCTL_HASH_SHA256	_IOW(JZHASH_IOC_MAGIC, 114, unsigned int)
#define IOCTL_HASH_SHA384	_IOW(JZHASH_IOC_MAGIC, 115, unsigned int)
#define IOCTL_HASH_SHA512	_IOW(JZHASH_IOC_MAGIC, 116, unsigned int)

struct hash_para {
	unsigned int digest_mode;	/* not used: the ioctl tells */
	unsigned char *src;		/* the message with its padding, which the caller has to add */
	unsigned char *dst;
	unsigned int plaintext_len;	/* a multiple of 64 bytes, of 128 for SHA384 and SHA512 */
	unsigned int crypttext_len;	/* the length of the digest */
};

#ifdef __KERNEL__

struct hash_operation {
	struct miscdevice hash_dev;
	struct resource *io_res;
	void __iomem *iomem;
	struct clk *clk;
	struct device *dev;
	unsigned long opened;
	struct mutex lock;
	struct hash_para para;

	dma_addr_t src_addr_p;
	void *src_addr_v;
	int irq;
	struct completion done_comp;
};

#define JZ_HASH_DMA_DATALEN (16 * 1024)
#define miscdev_to_hashops(mdev) (container_of(mdev, struct hash_operation, hash_dev))

static inline unsigned int hash_reg_read(struct hash_operation *hash, int offset)
{
	return readl(hash->iomem + offset);
}

static inline void hash_reg_write(struct hash_operation *hash, int offset, unsigned int val)
{
	writel(val, hash->iomem + offset);
}

static inline void hash_bit_set(struct hash_operation *hash, int offset, unsigned int bit)
{
	hash_reg_write(hash, offset, hash_reg_read(hash, offset) | bit);
}

#define HASH_HSCR	0x00	/* control */
#define HASH_HSSR	0x04	/* status */
#define HASH_HSINTM	0x08	/* interrupt mask */
#define HASH_HSSA	0x0C	/* DMA source address */
#define HASH_HSTC	0x10	/* transfer count, in 64 bytes */
#define HASH_HSDI	0x14	/* data input */
#define HASH_HSDO	0x18	/* data output */
#define HASH_HSCG	0x1C	/* clock gate */

#define HASH_HSCR_BASE	(3 << 28)
#define HASH_HSCR_MD5	(1 << 8)	/* byte order of MD5 */
#define HASH_HSCR_SHA	(1 << 7)	/* byte order of the SHA family */
#define HASH_HSCR_DMAS	(1 << 6)	/* start the DMA */
#define HASH_HSCR_DMAE	(1 << 5)	/* DMA enable */
#define HASH_HSCR_INIT	(1 << 4)	/* start a new digest */
#define HASH_HSCR_MODE	1		/* shift: MD5, SHA1, SHA224, SHA256, SHA384, SHA512 */
#define HASH_HSCR_EN	(1 << 0)

#define HASH_HSSR_MRD	(1 << 1)	/* all blocks done */
#define HASH_HSSR_ORD	(1 << 0)	/* one block done */

#endif /* __KERNEL__ */

#endif
