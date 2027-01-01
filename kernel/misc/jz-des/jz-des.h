#ifndef __JZ_DES_H__
#define __JZ_DES_H__

/* The interface of /dev/des, as in Ingenic's SDK. */

#define JZDES_IOC_MAGIC  'D'
#define IOCTL_DES_GET_PARA		_IOW(JZDES_IOC_MAGIC, 110, unsigned int)
/* The CBC chain starts again from the IV in each call, and after every 16 KiB within a call. */
#define IOCTL_DES_START_EN_PROCESSING	_IOW(JZDES_IOC_MAGIC, 111, unsigned int)
#define IOCTL_DES_START_DE_PROCESSING	_IOW(JZDES_IOC_MAGIC, 112, unsigned int)

typedef enum IN_UNF_CIPHER_WORK_MODE_E {
	IN_UNF_CIPHER_WORK_MODE_ECB = 0x0,
	IN_UNF_CIPHER_WORK_MODE_CBC = 0x1,
	IN_UNF_CIPHER_WORK_MODE_OTHER = 0x2
} IN_UNF_CIPHER_WORK_MODE;

typedef enum JZ_DES_STATUS_E {
	JZ_DES_STATUS_STOP = 0,
	JZ_DES_STATUS_WORK = 1
} JZ_DES_STATUS;

typedef enum JZ_DES_ALGORITHME_E {
	JZ_DES_ALGORITHME_SDES = 0,	/* DES */
	JZ_DES_ALGORITHME_TDES = 1,	/* triple DES */
	JZ_DES_ALGORITHME_OTHER = 2
} JZ_DES_ALGORITHME;

struct des_para {
	unsigned int status;
	unsigned int enworkmode;
	unsigned int algorithms;
	unsigned int desiv[2];		/* for CBC */
	unsigned int deskeys[6];	/* the first two for DES */
	unsigned int datalen;		/* a multiple of 8 bytes */
	unsigned char *src;
	unsigned char *dst;
	unsigned int donelen;		/* the length of the processed data */
};

#ifdef __KERNEL__

struct des_operation {
	struct miscdevice des_dev;
	struct resource *io_res;
	void __iomem *iomem;
	struct clk *clk;
	struct device *dev;
	unsigned long opened;
	struct mutex lock;
	struct des_para para;

	int dma_tx_type;
	int dma_rx_type;
	struct dma_chan *dma_chan_tx;
	struct dma_chan *dma_chan_rx;

	dma_addr_t src_addr_p;
	void *src_addr_v;
	dma_addr_t dst_addr_p;
	void *dst_addr_v;

	struct completion dma_tx_done_comp;
	struct completion dma_rx_done_comp;
};

#define JZ_DES_DMA_DATALEN (16 * 1024)
#define miscdev_to_desops(mdev) (container_of(mdev, struct des_operation, des_dev))

static inline unsigned int des_reg_read(struct des_operation *des, int offset)
{
	return readl(des->iomem + offset);
}

static inline void des_reg_write(struct des_operation *des, int offset, unsigned int val)
{
	writel(val, des->iomem + offset);
}

static inline void des_reg_bit(struct des_operation *des, int offset, unsigned int bit, int set)
{
	unsigned int val = des_reg_read(des, offset);

	des_reg_write(des, offset, set ? val | bit : val & ~bit);
}

#define DESCR1    0x00   /* control register 1 */
#define DESCR2    0x04   /* control register 2 */
#define DESSR     0x08   /* status */
#define DESK1L    0x10   /* keys: 1L, 1R, 2L, 2R, 3L, 3R */
#define DESIVL    0x28   /* IV, left */
#define DESIVR    0x2C   /* IV, right */
#define DESDIN    0x30   /* data input */
#define DESDOUT   0x34   /* data output */

#define DESCR1_EN	(1 << 0)
#define DESCR2_LITTLE	(1 << 4)
#define DESCR2_DECRYPT	(1 << 3)
#define DESCR2_CBC	(1 << 2)
#define DESCR2_TDES	(1 << 1)
#define DESCR2_DMA	(1 << 0)
#define DESSR_OUT_EMPTY	(1 << 0)

#endif /* __KERNEL__ */

#endif
