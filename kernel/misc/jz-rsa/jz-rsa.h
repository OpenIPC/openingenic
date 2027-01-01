#ifndef __JZ_RSA_H__
#define __JZ_RSA_H__

/* The interface of /dev/rsa, as in Ingenic's SDK. */

#define JZRSA_IOC_MAGIC		'R'
#define IOCTL_RSA_ENC_DEC	_IOW(JZRSA_IOC_MAGIC, 110, unsigned int)

/*
 * output = input ^ e_or_d mod n.  All numbers have rsa_mode bits.  e_or_d, n and input are 32-bit words, the lowest first;
 * output is a string of bytes, the highest first.
 */
struct rsa_data {
	unsigned int *e_or_d;
	unsigned int *n;
	unsigned int rsa_mode;		/* 1024 or 2048 */
	unsigned int *input;
	unsigned int inlen;		/* not used */
	unsigned int *output;
};

#ifdef __KERNEL__

#define RSA_MAX_WORDS	64

struct rsa_operation {
	struct miscdevice rsa_dev;
	struct resource *io_res;
	void __iomem *iomem;
	struct clk *clk;
	struct clk *divclk;		/* the engine's own clock */
	struct device *dev;
	unsigned long opened;
	struct mutex lock;
	u32 key[RSA_MAX_WORDS];
	u32 n[RSA_MAX_WORDS];
	u32 data[RSA_MAX_WORDS];
};

#define miscdev_to_rsaops(mdev) (container_of(mdev, struct rsa_operation, rsa_dev))

static inline unsigned int rsa_reg_read(struct rsa_operation *rsa, int offset)
{
	return readl(rsa->iomem + offset);
}

static inline void rsa_reg_write(struct rsa_operation *rsa, int offset, unsigned int val)
{
	writel(val, rsa->iomem + offset);
}

static inline void rsa_bit_set(struct rsa_operation *rsa, int offset, unsigned int bit)
{
	rsa_reg_write(rsa, offset, rsa_reg_read(rsa, offset) | bit);
}

static inline void rsa_bit_clr(struct rsa_operation *rsa, int offset, unsigned int bit)
{
	rsa_reg_write(rsa, offset, rsa_reg_read(rsa, offset) & ~bit);
}

#define RSAC	0x00	/* control and status */
#define RSAE	0x04	/* exponent */
#define RSAN	0x08	/* modulus */
#define RSAM	0x0C	/* message */
#define RSAP	0x10	/* result */

#define RSAC_EN		(1 << 0)	/* a rising edge empties the FIFOs */
#define RSAC_PRES	(1 << 1)	/* start the preparation */
#define RSAC_PRED	(1 << 2)	/* preparation done */
#define RSAC_PROS	(1 << 4)	/* start the calculation */
#define RSAC_PROD	(1 << 5)	/* calculation done */
#define RSAC_2048	(1 << 7)
#define RSAC_EMPTY	(1 << 9)	/* no result to read */
#define RSAC_DONE	(1 << 2 | 1 << 3 | 1 << 5 | 1 << 6)
#define RSAC_DEFAULT	0x30000

#endif /* __KERNEL__ */

#endif
