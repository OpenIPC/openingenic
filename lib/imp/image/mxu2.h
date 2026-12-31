/* SPDX-License-Identifier: MIT
 * Inner loops in Ingenic's MXU2 (128 bits, $vr0-$vr31), for XBurst1.  GNU as
 * does not know it, hence the words.  The compiler does not use $vr.
 * Build with -DNO_MXU to do without. */
#ifndef MXU2_H
#define MXU2_H
#if !defined(NO_MXU) && (defined(T10) || defined(T20) || defined(T30) || defined(T31))
#define MXU2 1

/* The kernel leaves the vector unit off in every new thread.  At the first MXU2
 * instruction of a thread it compares the four words there with these; it
 * switches the unit on for that thread if they are equal, else it sends SIGILL.
 * So this comes before any other MXU2 instruction in every function that can be
 * called from outside, since it may be the first in its thread.  Once the unit is
 * on, the words only load constants into $vr0-$vr3. */
static inline void mxu_unlock(void)
{
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x7000600c	# lib $vr0,12\n"
		".word 0x7000184c	# lib $vr1,3\n"
		".word 0x7000008c	# lib $vr2,0\n"
		".word 0x700048cc	# lib $vr3,9\n"
		".set pop\n");
}

/* One step of a horizontal scaler: up to eight results from the 32 bytes at off.
 * Result i is made of the bytes that at[2*i] and at[2*i+1] select, times weight[2*i]
 * and weight[2*i+1].  AT(k) selects byte k. */
struct step { uint8_t at[16], weight[16]; int off, len, pad[2]; };
#define AT(k) ((k)<16 ? 2*(k) : 2*(k)-31)

static const uint8_t mxu_odd[16] __attribute__((aligned(16))) = {
	2,6,10,14, 18,22,26,30, 3,7,11,15, 19,23,27,31 };

/* n steps; the end of one is overwritten by the next, and up to 7 values follow
 * the last */
static inline void mxu_spread(uint16_t *v, const uint8_t *r, const struct step *t, int n)
{
	register uint16_t *a0 __asm__("$4") = v;
	register const uint8_t *a1 __asm__("$5") = r;
	register const struct step *a2 __asm__("$6") = t, *a3 __asm__("$7") = t+n;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		"1:\n"
		"lw $8,32($6)\n"
		".word 0x70c00094	# lu1q $vr2,0($6)\n"
		".word 0x70c080d4	# lu1q $vr3,16($6)\n"
		"addu $8,$5,$8\n"
		".word 0x71000014	# lu1q $vr0,0($8)\n"
		".word 0x71008054	# lu1q $vr1,16($8)\n"
		"lw $9,36($6)\n"
		"addiu $6,$6,48\n"
		".word 0x70400818	# shufv $vr0,$vr1,$vr0,$vr2\n"
		".word 0x4a430029	# dotpuh $vr0,$vr0,$vr3\n"
		".word 0x7080001c	# su1q $vr0,0($4)\n"
		"bne $6,$7,1b\n"
		"addu $4,$4,$9\n"
		".set pop\n"
		: "+r"(a0), "+r"(a2) : "r"(a1), "r"(a3) : "$8", "$9", "memory");
}

/* d[i] = (r[i]*g + s[i]*f) >> 8 for n values, a multiple of 16 */
static inline void mxu_blend(uint8_t *d, const uint16_t *r, const uint16_t *s, int n, unsigned g, unsigned f)
{
	register const uint16_t *a1 __asm__("$5") = r;
	register const uint16_t *a2 __asm__("$6") = s;
	register const uint16_t *a3 __asm__("$7") = r+n;
	register uint8_t *a0 __asm__("$4") = d;
	register unsigned t0 __asm__("$8") = g;
	register unsigned t1 __asm__("$9") = f;
	register const uint8_t *t2 __asm__("$10") = mxu_odd;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x4bc0403d	# mfcpuh $vr0,$8\n"
		".word 0x4bc0487d	# mfcpuh $vr1,$9\n"
		".word 0x71400094	# lu1q $vr2,0($10)\n"
		"1:\n"
		".word 0x70a000d4	# lu1q $vr3,0($5)\n"
		".word 0x70a08114	# lu1q $vr4,16($5)\n"
		".word 0x70c00154	# lu1q $vr5,0($6)\n"
		".word 0x70c08194	# lu1q $vr6,16($6)\n"
		".word 0x4a4018c5	# mulh $vr3,$vr3,$vr0\n"
		".word 0x4a402105	# mulh $vr4,$vr4,$vr0\n"
		".word 0x4a412945	# mulh $vr5,$vr5,$vr1\n"
		".word 0x4a413185	# mulh $vr6,$vr6,$vr1\n"
		".word 0x4a2518d9	# adduuh $vr3,$vr3,$vr5\n"
		".word 0x4a262119	# adduuh $vr4,$vr4,$vr6\n"
		".word 0x704320d8	# shufv $vr3,$vr4,$vr3,$vr2\n"
		"addiu $5,$5,32\n"
		"addiu $6,$6,32\n"
		".word 0x708000dc	# su1q $vr3,0($4)\n"
		"bne $5,$7,1b\n"
		"addiu $4,$4,16\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a3), "r"(t0), "r"(t1), "r"(t2) : "memory");
}

/* d[i] = s[2*i] for n bytes, a multiple of 16 */
static inline void v_even(uint8_t *d, const uint8_t *s, int n)
{
	static const uint8_t even[16] __attribute__((aligned(16))) = {
		0,4,8,12, 16,20,24,28, 1,5,9,13, 17,21,25,29 };
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = s;
	register uint8_t *a2 __asm__("$6") = d+n;
	register const uint8_t *t0 __asm__("$8") = even;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x71000094	# lu1q $vr2,0($8)\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x70a08054	# lu1q $vr1,16($5)\n"
		"addiu $4,$4,16\n"
		".word 0x70400818	# shufv $vr0,$vr1,$vr0,$vr2\n"
		"addiu $5,$5,32\n"
		"bne $4,$6,1b\n"
		".word 0x709f801c	# su1q $vr0,-16($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2), "r"(t0) : "memory");
}

/* d[i] = |a[i]-b[i]| > t for n bytes, a multiple of 16 */
static inline void v_differ(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = a;
	register const uint8_t *a2 __asm__("$6") = b;
	register uint8_t *a3 __asm__("$7") = d+n;
	register int t0 __asm__("$8") = t;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x4bc040bc	# mfcpub $vr2,$8\n"
		".word 0x700008cc	# lib $vr3,1\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x70c00054	# lu1q $vr1,0($6)\n"
		"addiu $4,$4,16\n"
		".word 0x4a21000c	# subuab $vr0,$vr0,$vr1\n"
		"addiu $5,$5,16\n"
		".word 0x4a001034	# cltub $vr0,$vr2,$vr0\n"
		"addiu $6,$6,16\n"
		".word 0x4a030014	# minub $vr0,$vr0,$vr3\n"
		"bne $4,$7,1b\n"
		".word 0x709f801c	# su1q $vr0,-16($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a3), "r"(t0) : "memory");
}

/* d[i] = |a[i]-b[i]|, or 0 below t, for n bytes, a multiple of 16 */
static inline void v_far(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = a;
	register const uint8_t *a2 __asm__("$6") = b;
	register uint8_t *a3 __asm__("$7") = d+n;
	register int t0 __asm__("$8") = t;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x4bc040bc	# mfcpub $vr2,$8\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x70c00054	# lu1q $vr1,0($6)\n"
		"addiu $4,$4,16\n"
		".word 0x4a21000c	# subuab $vr0,$vr0,$vr1\n"
		"addiu $5,$5,16\n"
		".word 0x4a00107c	# cleub $vr1,$vr2,$vr0\n"
		"addiu $6,$6,16\n"
		".word 0x4a010014	# minub $vr0,$vr0,$vr1\n"
		"bne $4,$7,1b\n"
		".word 0x709f801c	# su1q $vr0,-16($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a3), "r"(t0) : "memory");
}

/* d[i] = smallest of p[i], q[i], r[i] for n bytes, a multiple of 16 */
static inline void v_min3(uint8_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = p;
	register const uint8_t *a2 __asm__("$6") = q;
	register const uint8_t *a3 __asm__("$7") = r;
	register uint8_t *t0 __asm__("$8") = d+n;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x70c00054	# lu1q $vr1,0($6)\n"
		".word 0x70e00094	# lu1q $vr2,0($7)\n"
		"addiu $4,$4,16\n"
		".word 0x4a010014	# minub $vr0,$vr0,$vr1\n"
		"addiu $5,$5,16\n"
		"addiu $6,$6,16\n"
		".word 0x4a020014	# minub $vr0,$vr0,$vr2\n"
		"addiu $7,$7,16\n"
		"bne $4,$8,1b\n"
		".word 0x709f801c	# su1q $vr0,-16($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) : "r"(t0) : "memory");
}

/* the same, and the sum of each two added to a value of d */
static inline void v_min3_add(uint16_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	register uint16_t *a0 __asm__("$4") = d, *t0 __asm__("$8") = d+n/2;
	register const uint8_t *a1 __asm__("$5") = p, *a2 __asm__("$6") = q, *a3 __asm__("$7") = r;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x7000090c	# lib $vr4,1\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		".word 0x70c00054	# lu1q $vr1,0($6)\n"
		".word 0x70e00094	# lu1q $vr2,0($7)\n"
		".word 0x708000d4	# lu1q $vr3,0($4)\n"
		".word 0x4a010014	# minub $vr0,$vr0,$vr1\n"
		"addiu $5,$5,16\n"
		"addiu $6,$6,16\n"
		".word 0x4a020014	# minub $vr0,$vr0,$vr2\n"
		"addiu $7,$7,16\n"
		".word 0x4a402029	# dotpuh $vr0,$vr4,$vr0\n"
		"addiu $4,$4,16\n"
		".word 0x4a230019	# adduuh $vr0,$vr0,$vr3\n"
		"bne $4,$8,1b\n"
		".word 0x709f801c	# su1q $vr0,-16($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) : "r"(t0) : "memory");
}

/* sum[k+1] = sum[k] + the 16 bytes at c+16*k, for n bytes, a multiple of 16 */
static inline void v_sum(int *sum, const uint8_t *c, int n)
{
	register int *a0 __asm__("$4") = sum;
	register const uint8_t *a1 __asm__("$5") = c;
	register const uint8_t *a2 __asm__("$6") = c+n;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x7000088c	# lib $vr2,1\n"
		".word 0x700008cd	# lih $vr3,1\n"
		".word 0x7000090e	# liw $vr4,1\n"
		"lw $8,0($4)\n"
		"1:\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		"addiu $5,$5,16\n"
		".word 0x4a401029	# dotpuh $vr0,$vr2,$vr0\n"
		".word 0x4a40182a	# dotpuw $vr0,$vr3,$vr0\n"
		".word 0x4a40202b	# dotpud $vr0,$vr4,$vr0\n"
		"addiu $4,$4,4\n"
		".word 0x72004834	# mtcpuuw $9,$vr0[0]\n"
		".word 0x72025034	# mtcpuuw $10,$vr0[2]\n"
		"addu $8,$8,$9\n"
		"addu $8,$8,$10\n"
		"bne $5,$6,1b\n"
		"sw $8,0($4)\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2) : "$8", "$9", "$10", "memory");
}

#ifdef T31
/* Transpose 16x16 bytes: byte rows of 16, line j of s becomes column j of d */
static inline void mxu_turn16(uint8_t *d, int dstep, const uint8_t *s, int sstep)
{
	static const uint8_t zip[32] __attribute__((aligned(16))) = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = s, *t0 __asm__("$8") = zip;
	register int a2 __asm__("$6") = dstep, a3 __asm__("$7") = sstep;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x71000794	# lu1q $vr30,0($8)\n"
		".word 0x710087d4	# lu1q $vr31,16($8)\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00054	# lu1q $vr1,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00094	# lu1q $vr2,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a000d4	# lu1q $vr3,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00114	# lu1q $vr4,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00154	# lu1q $vr5,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00194	# lu1q $vr6,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a001d4	# lu1q $vr7,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00214	# lu1q $vr8,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00254	# lu1q $vr9,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00294	# lu1q $vr10,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a002d4	# lu1q $vr11,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00314	# lu1q $vr12,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00354	# lu1q $vr13,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00394	# lu1q $vr14,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a003d4	# lu1q $vr15,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x73c04418	# shufv $vr16,$vr8,$vr0,$vr30\n"
		".word 0x73e04218	# shufv $vr8,$vr8,$vr0,$vr31\n"
		".word 0x73c14818	# shufv $vr0,$vr9,$vr1,$vr30\n"
		".word 0x73e14a58	# shufv $vr9,$vr9,$vr1,$vr31\n"
		".word 0x73c25058	# shufv $vr1,$vr10,$vr2,$vr30\n"
		".word 0x73e25298	# shufv $vr10,$vr10,$vr2,$vr31\n"
		".word 0x73c35898	# shufv $vr2,$vr11,$vr3,$vr30\n"
		".word 0x73e35ad8	# shufv $vr11,$vr11,$vr3,$vr31\n"
		".word 0x73c460d8	# shufv $vr3,$vr12,$vr4,$vr30\n"
		".word 0x73e46318	# shufv $vr12,$vr12,$vr4,$vr31\n"
		".word 0x73c56918	# shufv $vr4,$vr13,$vr5,$vr30\n"
		".word 0x73e56b58	# shufv $vr13,$vr13,$vr5,$vr31\n"
		".word 0x73c67158	# shufv $vr5,$vr14,$vr6,$vr30\n"
		".word 0x73e67398	# shufv $vr14,$vr14,$vr6,$vr31\n"
		".word 0x73c77998	# shufv $vr6,$vr15,$vr7,$vr30\n"
		".word 0x73e77bd8	# shufv $vr15,$vr15,$vr7,$vr31\n"
		".word 0x73d019d8	# shufv $vr7,$vr3,$vr16,$vr30\n"
		".word 0x73f018d8	# shufv $vr3,$vr3,$vr16,$vr31\n"
		".word 0x73c86418	# shufv $vr16,$vr12,$vr8,$vr30\n"
		".word 0x73e86318	# shufv $vr12,$vr12,$vr8,$vr31\n"
		".word 0x73c02218	# shufv $vr8,$vr4,$vr0,$vr30\n"
		".word 0x73e02118	# shufv $vr4,$vr4,$vr0,$vr31\n"
		".word 0x73c96818	# shufv $vr0,$vr13,$vr9,$vr30\n"
		".word 0x73e96b58	# shufv $vr13,$vr13,$vr9,$vr31\n"
		".word 0x73c12a58	# shufv $vr9,$vr5,$vr1,$vr30\n"
		".word 0x73e12958	# shufv $vr5,$vr5,$vr1,$vr31\n"
		".word 0x73ca7058	# shufv $vr1,$vr14,$vr10,$vr30\n"
		".word 0x73ea7398	# shufv $vr14,$vr14,$vr10,$vr31\n"
		".word 0x73c23298	# shufv $vr10,$vr6,$vr2,$vr30\n"
		".word 0x73e23198	# shufv $vr6,$vr6,$vr2,$vr31\n"
		".word 0x73cb7898	# shufv $vr2,$vr15,$vr11,$vr30\n"
		".word 0x73eb7bd8	# shufv $vr15,$vr15,$vr11,$vr31\n"
		".word 0x73c74ad8	# shufv $vr11,$vr9,$vr7,$vr30\n"
		".word 0x73e74a58	# shufv $vr9,$vr9,$vr7,$vr31\n"
		".word 0x73c329d8	# shufv $vr7,$vr5,$vr3,$vr30\n"
		".word 0x73e32958	# shufv $vr5,$vr5,$vr3,$vr31\n"
		".word 0x73d008d8	# shufv $vr3,$vr1,$vr16,$vr30\n"
		".word 0x73f00858	# shufv $vr1,$vr1,$vr16,$vr31\n"
		".word 0x73cc7418	# shufv $vr16,$vr14,$vr12,$vr30\n"
		".word 0x73ec7398	# shufv $vr14,$vr14,$vr12,$vr31\n"
		".word 0x73c85318	# shufv $vr12,$vr10,$vr8,$vr30\n"
		".word 0x73e85298	# shufv $vr10,$vr10,$vr8,$vr31\n"
		".word 0x73c43218	# shufv $vr8,$vr6,$vr4,$vr30\n"
		".word 0x73e43198	# shufv $vr6,$vr6,$vr4,$vr31\n"
		".word 0x73c01118	# shufv $vr4,$vr2,$vr0,$vr30\n"
		".word 0x73e01098	# shufv $vr2,$vr2,$vr0,$vr31\n"
		".word 0x73cd7818	# shufv $vr0,$vr15,$vr13,$vr30\n"
		".word 0x73ed7bd8	# shufv $vr15,$vr15,$vr13,$vr31\n"
		".word 0x73cb6358	# shufv $vr13,$vr12,$vr11,$vr30\n"
		".word 0x73eb6318	# shufv $vr12,$vr12,$vr11,$vr31\n"
		".word 0x73c952d8	# shufv $vr11,$vr10,$vr9,$vr30\n"
		".word 0x73e95298	# shufv $vr10,$vr10,$vr9,$vr31\n"
		".word 0x73c74258	# shufv $vr9,$vr8,$vr7,$vr30\n"
		".word 0x73e74218	# shufv $vr8,$vr8,$vr7,$vr31\n"
		".word 0x73c531d8	# shufv $vr7,$vr6,$vr5,$vr30\n"
		".word 0x73e53198	# shufv $vr6,$vr6,$vr5,$vr31\n"
		".word 0x73c32158	# shufv $vr5,$vr4,$vr3,$vr30\n"
		".word 0x73e32118	# shufv $vr4,$vr4,$vr3,$vr31\n"
		".word 0x73c110d8	# shufv $vr3,$vr2,$vr1,$vr30\n"
		".word 0x73e11098	# shufv $vr2,$vr2,$vr1,$vr31\n"
		".word 0x73d00058	# shufv $vr1,$vr0,$vr16,$vr30\n"
		".word 0x73f00018	# shufv $vr0,$vr0,$vr16,$vr31\n"
		".word 0x73ce7c18	# shufv $vr16,$vr15,$vr14,$vr30\n"
		".word 0x73ee7bd8	# shufv $vr15,$vr15,$vr14,$vr31\n"
		".word 0x7080035c	# su1q $vr13,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080031c	# su1q $vr12,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708002dc	# su1q $vr11,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080029c	# su1q $vr10,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080025c	# su1q $vr9,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080021c	# su1q $vr8,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708001dc	# su1q $vr7,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080019c	# su1q $vr6,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080015c	# su1q $vr5,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080011c	# su1q $vr4,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708000dc	# su1q $vr3,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080009c	# su1q $vr2,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080005c	# su1q $vr1,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080001c	# su1q $vr0,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080041c	# su1q $vr16,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708003dc	# su1q $vr15,0($4)\n"
		"addu $4,$4,$6\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2), "r"(a3), "r"(t0) : "memory");
}

/* Transpose 8x8 pairs of bytes: byte rows of 16, line j of s becomes column j of d */
static inline void mxu_turn8(uint8_t *d, int dstep, const uint8_t *s, int sstep)
{
	static const uint8_t zip[32] __attribute__((aligned(16))) = { 0, 2, 1, 3, 4, 6, 5, 7, 8, 10, 9, 11, 12, 14, 13, 15, 16, 18, 17, 19, 20, 22, 21, 23, 24, 26, 25, 27, 28, 30, 29, 31 };
	register uint8_t *a0 __asm__("$4") = d;
	register const uint8_t *a1 __asm__("$5") = s, *t0 __asm__("$8") = zip;
	register int a2 __asm__("$6") = dstep, a3 __asm__("$7") = sstep;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x71000794	# lu1q $vr30,0($8)\n"
		".word 0x710087d4	# lu1q $vr31,16($8)\n"
		".word 0x70a00014	# lu1q $vr0,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00054	# lu1q $vr1,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00094	# lu1q $vr2,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a000d4	# lu1q $vr3,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00114	# lu1q $vr4,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00154	# lu1q $vr5,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a00194	# lu1q $vr6,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x70a001d4	# lu1q $vr7,0($5)\n"
		"addu $5,$5,$7\n"
		".word 0x73c02218	# shufv $vr8,$vr4,$vr0,$vr30\n"
		".word 0x73e02118	# shufv $vr4,$vr4,$vr0,$vr31\n"
		".word 0x73c12818	# shufv $vr0,$vr5,$vr1,$vr30\n"
		".word 0x73e12958	# shufv $vr5,$vr5,$vr1,$vr31\n"
		".word 0x73c23058	# shufv $vr1,$vr6,$vr2,$vr30\n"
		".word 0x73e23198	# shufv $vr6,$vr6,$vr2,$vr31\n"
		".word 0x73c33898	# shufv $vr2,$vr7,$vr3,$vr30\n"
		".word 0x73e339d8	# shufv $vr7,$vr7,$vr3,$vr31\n"
		".word 0x73c808d8	# shufv $vr3,$vr1,$vr8,$vr30\n"
		".word 0x73e80858	# shufv $vr1,$vr1,$vr8,$vr31\n"
		".word 0x73c43218	# shufv $vr8,$vr6,$vr4,$vr30\n"
		".word 0x73e43198	# shufv $vr6,$vr6,$vr4,$vr31\n"
		".word 0x73c01118	# shufv $vr4,$vr2,$vr0,$vr30\n"
		".word 0x73e01098	# shufv $vr2,$vr2,$vr0,$vr31\n"
		".word 0x73c53818	# shufv $vr0,$vr7,$vr5,$vr30\n"
		".word 0x73e539d8	# shufv $vr7,$vr7,$vr5,$vr31\n"
		".word 0x73c32158	# shufv $vr5,$vr4,$vr3,$vr30\n"
		".word 0x73e32118	# shufv $vr4,$vr4,$vr3,$vr31\n"
		".word 0x73c110d8	# shufv $vr3,$vr2,$vr1,$vr30\n"
		".word 0x73e11098	# shufv $vr2,$vr2,$vr1,$vr31\n"
		".word 0x73c80058	# shufv $vr1,$vr0,$vr8,$vr30\n"
		".word 0x73e80018	# shufv $vr0,$vr0,$vr8,$vr31\n"
		".word 0x73c63a18	# shufv $vr8,$vr7,$vr6,$vr30\n"
		".word 0x73e639d8	# shufv $vr7,$vr7,$vr6,$vr31\n"
		".word 0x7080015c	# su1q $vr5,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080011c	# su1q $vr4,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708000dc	# su1q $vr3,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080009c	# su1q $vr2,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080005c	# su1q $vr1,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080001c	# su1q $vr0,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x7080021c	# su1q $vr8,0($4)\n"
		"addu $4,$4,$6\n"
		".word 0x708001dc	# su1q $vr7,0($4)\n"
		"addu $4,$4,$6\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2), "r"(a3), "r"(t0) : "memory");
}
#endif
#elif !defined(VEC_MXU3)
static inline void mxu_unlock(void) { }
#endif
#endif
