/* SPDX-License-Identifier: MIT
 * Loops of vec.h in Ingenic's MXU3 (512 bits, $vr0-$vr31; $vrN[0] and $vrN[1]
 * are the halves), for XBurst2.  Only with -DMXU3: not confirmed on a camera
 * yet.  Written as in mxu2.h; every instruction occurs in the original with C
 * code beside it that does the same, unaligned lao and sao included. */
#ifndef MXU3_H
#define MXU3_H
#if defined(MXU3) && !defined(NO_MXU) && (defined(T40) || defined(T41))
#define VEC_MXU3 1
#include <sched.h>

/* The kernel switches MXU3 on at a thread's first MXU3 instruction; unlike MXU2
 * it asks for nothing.  But only CPU 0 of T40 has MXU3, on CPU 1 the kernel
 * sends SIGILL.  So the thread is bound to CPU 0, for good, as the original
 * does it on T40 and T41. */
static inline void mxu_unlock(void)
{
	cpu_set_t set;
	CPU_ZERO(&set);
	CPU_SET(0, &set);
	sched_setaffinity(0, sizeof set, &set);
}

static inline void v_even(uint8_t *d, const uint8_t *s, int n)
{
	register uint8_t *a0 __asm__("$4") = d, *a2 __asm__("$6") = d+n;
	register const uint8_t *a1 __asm__("$5") = s;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		"1:\n"
		".word 0x70a01811	# lao $vr0[0],0($5)\n"
		".word 0x70a15811	# lao $vr0[1],32($5)\n"
		".word 0x70a21851	# lao $vr1[0],64($5)\n"
		".word 0x70a35851	# lao $vr1[1],96($5)\n"
		".word 0x71c00034	# gtb $vr0,$vr0\n"
		".word 0x71c00874	# gtb $vr1,$vr1\n"
		".word 0x70000035	# gt2w $vr0[0],$vr0,0\n"
		".word 0x70000875	# gt2w $vr1[0],$vr1,0\n"
		".word 0x70e00838	# ilveo $vr0,$vr0,$vr1\n"
		"addiu $5,$5,128\n"
		".word 0x708000d5	# sao $vr0[0],0($4)\n"
		".word 0x708102d5	# sao $vr0[1],32($4)\n"
		"addiu $4,$4,64\n"
		"bne $4,$6,1b\n"
		"nop\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1) : "r"(a2) : "memory");
}

static inline void v_differ(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	register uint8_t *a0 __asm__("$4") = d, *a3 __asm__("$7") = d+n;
	register const uint8_t *a1 __asm__("$5") = a, *a2 __asm__("$6") = b;
	register int *t0 __asm__("$8") = &t;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x71000010	# law $vr0[0],0($8)\n"
		".word 0x70000030	# repib $vr0,$vr0[0]\n"
		".word 0x71a001b1	# extubl $vr6,$vr0\n"
		".word 0x4b000848	# lih $vr1,257\n"
		"1:\n"
		".word 0x70a01891	# lao $vr2[0],0($5)\n"
		".word 0x70a15891	# lao $vr2[1],32($5)\n"
		".word 0x70c018d1	# lao $vr3[0],0($6)\n"
		".word 0x70c158d1	# lao $vr3[1],32($6)\n"
		".word 0x71a01131	# extubl $vr4,$vr2\n"
		".word 0x71a81171	# extubh $vr5,$vr2\n"
		".word 0x4a841928	# wsububl $vr4,$vr4,$vr3\n"
		".word 0x4a85196a	# wsububh $vr5,$vr5,$vr3\n"
		".word 0x4a84010d	# absh $vr4,$vr4\n"
		".word 0x4a85014d	# absh $vr5,$vr5\n"
		".word 0x4a062135	# cltsh $vr4,$vr6,$vr4\n"
		".word 0x4a062975	# cltsh $vr5,$vr6,$vr5\n"
		".word 0x71c02134	# gtb $vr4,$vr4\n"
		".word 0x71c02974	# gtb $vr5,$vr5\n"
		".word 0x70002135	# gt2w $vr4[0],$vr4,0\n"
		".word 0x70002975	# gt2w $vr5[0],$vr5,0\n"
		".word 0x70e428b8	# ilveo $vr2,$vr4,$vr5\n"
		".word 0x4a620882	# andv $vr2,$vr2,$vr1\n"
		"addiu $5,$5,64\n"
		"addiu $6,$6,64\n"
		".word 0x708010d5	# sao $vr2[0],0($4)\n"
		".word 0x708112d5	# sao $vr2[1],32($4)\n"
		"addiu $4,$4,64\n"
		"bne $4,$7,1b\n"
		"nop\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a3), "r"(t0) : "memory");
}

static inline void v_far(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	register uint8_t *a0 __asm__("$4") = d, *a3 __asm__("$7") = d+n;
	register const uint8_t *a1 __asm__("$5") = a, *a2 __asm__("$6") = b;
	register int *t0 __asm__("$8") = &t;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		".word 0x71000010	# law $vr0[0],0($8)\n"
		".word 0x70000030	# repib $vr0,$vr0[0]\n"
		"1:\n"
		".word 0x70a01891	# lao $vr2[0],0($5)\n"
		".word 0x70a15891	# lao $vr2[1],32($5)\n"
		".word 0x70c018d1	# lao $vr3[0],0($6)\n"
		".word 0x70c158d1	# lao $vr3[1],32($6)\n"
		".word 0x71a01131	# extubl $vr4,$vr2\n"
		".word 0x71a81171	# extubh $vr5,$vr2\n"
		".word 0x4a841928	# wsububl $vr4,$vr4,$vr3\n"
		".word 0x4a85196a	# wsububh $vr5,$vr5,$vr3\n"
		".word 0x4a84010d	# absh $vr4,$vr4\n"
		".word 0x4a85014d	# absh $vr5,$vr5\n"
		".word 0x71c02134	# gtb $vr4,$vr4\n"
		".word 0x71c02974	# gtb $vr5,$vr5\n"
		".word 0x70002135	# gt2w $vr4[0],$vr4,0\n"
		".word 0x70002975	# gt2w $vr5[0],$vr5,0\n"
		".word 0x70e428b8	# ilveo $vr2,$vr4,$vr5\n"
		".word 0x4a0010f8	# cleub $vr3,$vr0,$vr2\n"
		".word 0x4a621882	# andv $vr2,$vr2,$vr3\n"
		"addiu $5,$5,64\n"
		"addiu $6,$6,64\n"
		".word 0x708010d5	# sao $vr2[0],0($4)\n"
		".word 0x708112d5	# sao $vr2[1],32($4)\n"
		"addiu $4,$4,64\n"
		"bne $4,$7,1b\n"
		"nop\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a3), "r"(t0) : "memory");
}

static inline void v_min3(uint8_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	register uint8_t *a0 __asm__("$4") = d, *t0 __asm__("$8") = d+n;
	register const uint8_t *a1 __asm__("$5") = p, *a2 __asm__("$6") = q, *a3 __asm__("$7") = r;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		"1:\n"
		".word 0x70a01811	# lao $vr0[0],0($5)\n"
		".word 0x70a15811	# lao $vr0[1],32($5)\n"
		".word 0x70c01851	# lao $vr1[0],0($6)\n"
		".word 0x70c15851	# lao $vr1[1],32($6)\n"
		".word 0x70e01891	# lao $vr2[0],0($7)\n"
		".word 0x70e15891	# lao $vr2[1],32($7)\n"
		".word 0x4a000800	# minub $vr0,$vr0,$vr1\n"
		".word 0x4a001000	# minub $vr0,$vr0,$vr2\n"
		"addiu $5,$5,64\n"
		"addiu $6,$6,64\n"
		"addiu $7,$7,64\n"
		".word 0x708000d5	# sao $vr0[0],0($4)\n"
		".word 0x708102d5	# sao $vr0[1],32($4)\n"
		"addiu $4,$4,64\n"
		"bne $4,$8,1b\n"
		"nop\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) : "r"(t0) : "memory");
}

#define V_ADDED 1
/* addw adds two 16-bit values at a time: the sums stay below 65536 */
static inline void v_min3_add(uint16_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	register uint16_t *a0 __asm__("$4") = d, *t0 __asm__("$8") = d+n;
	register const uint8_t *a1 __asm__("$5") = p, *a2 __asm__("$6") = q, *a3 __asm__("$7") = r;
	__asm__ volatile(
		".set push\n.set noreorder\n"
		"1:\n"
		".word 0x70a01811	# lao $vr0[0],0($5)\n"
		".word 0x70a15811	# lao $vr0[1],32($5)\n"
		".word 0x70c01851	# lao $vr1[0],0($6)\n"
		".word 0x70c15851	# lao $vr1[1],32($6)\n"
		".word 0x70e01891	# lao $vr2[0],0($7)\n"
		".word 0x70e15891	# lao $vr2[1],32($7)\n"
		".word 0x4a000800	# minub $vr0,$vr0,$vr1\n"
		".word 0x4a001000	# minub $vr0,$vr0,$vr2\n"
		".word 0x708018d1	# lao $vr3[0],0($4)\n"
		".word 0x708158d1	# lao $vr3[1],32($4)\n"
		".word 0x70821911	# lao $vr4[0],64($4)\n"
		".word 0x70835911	# lao $vr4[1],96($4)\n"
		".word 0x71a00071	# extubl $vr1,$vr0\n"
		".word 0x71a800b1	# extubh $vr2,$vr0\n"
		".word 0x4a8118c2	# addw $vr3,$vr1,$vr3\n"
		".word 0x4a822102	# addw $vr4,$vr2,$vr4\n"
		"addiu $5,$5,64\n"
		"addiu $6,$6,64\n"
		"addiu $7,$7,64\n"
		".word 0x708018d5	# sao $vr3[0],0($4)\n"
		".word 0x70811ad5	# sao $vr3[1],32($4)\n"
		".word 0x708220d5	# sao $vr4[0],64($4)\n"
		".word 0x708322d5	# sao $vr4[1],96($4)\n"
		"addiu $4,$4,128\n"
		"bne $4,$8,1b\n"
		"nop\n"
		".set pop\n"
		: "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) : "r"(t0) : "memory");
}

/* MXU3 instructions for sums across a register occur nowhere in the original;
 * bytes of 0 and 1 are added fast enough four at a time. */
static inline void v_sum(int *sum, const uint8_t *c, int n)
{
	int i, k = *sum;
	for (i=0; i<n; i+=16, c+=16) {
		const uint32_t __attribute__((__may_alias__)) *w = (const void *)c;
		k += (w[0]+w[1]+w[2]+w[3])*0x01010101 >> 24;
		*++sum = k;
	}
}
#endif
#endif
