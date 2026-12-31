/*
 * Picture size as a function of QP.
 *
 * The size is taken to fall by a constant factor per QP step. The factor is learned per picture type;
 * it starts at 2^(1/6), one doubling in six steps, as the quantiser step does. Factors are integers in
 * 1/10000 and every QP step is one rounded division, so results depend on the number of steps.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

/* round(2^(6.5 + i / 6)); [51] is 1 << 15. Also loaded by the hardware rate control. */
const uint32_t rc_qp_scale[103] = {
	91, 102, 114, 128, 144, 161,
	181, 203, 228, 256, 287, 323,
	362, 406, 456, 512, 575, 645,
	724, 813, 912, 1024, 1149, 1290,
	1448, 1625, 1825, 2048, 2299, 2580,
	2896, 3251, 3649, 4096, 4598, 5161,
	5793, 6502, 7298, 8192, 9195, 10321,
	11585, 13004, 14596, 16384, 18390, 20643,
	23170, 26008, 29193, 32768, 36781, 41285,
	46341, 52016, 58386, 65536, 73562, 82570,
	92682, 104032, 116772, 131072, 147123, 165140,
	185364, 208064, 233544, 262144, 294247, 330281,
	370728, 416128, 467088, 524288, 588493, 660561,
	741455, 832255, 934175, 1048576, 1176987, 1321123,
	1482910, 1664511, 1868350, 2097152, 2353974, 2642246,
	2965821, 3329021, 3736700, 4194304, 4707947, 5284492,
	5931642, 6658043, 7473400, 8388608, 9415894, 10568984,
	11863283,
};

static uint32_t one_down(uint32_t v, uint32_t step)
{
	return muldiv(v, STEP_ONE, step);
}

static uint32_t one_up(uint32_t v, uint32_t step)
{
	return muldiv(v, step, STEP_ONE);
}

/* steps > 0: smaller, as with a higher QP */
uint32_t scale_qp(uint32_t v, int steps, uint32_t step)
{
	for (; steps > 0; steps--)
		v = one_down(v, step);
	for (; steps < 0; steps++)
		v = one_up(v, step);
	return v;
}

/* Size at QP `to` of a picture that had `bits` at `from`; not further than max_steps away. */
uint32_t predict_size(uint32_t bits, uint16_t from, uint16_t to, uint32_t step, int max_steps)
{
	int steps = to - from;

	if (!step)
		return (uint64_t)rc_qp_scale[clamp(51 - steps, 0, 102)] * bits >> 15;
	/* the maximal QP may have been set below the last one meanwhile; the original aborts here */
	if (max_steps < 0)
		max_steps = 0;
	return scale_qp(bits, clamp(steps, -max_steps, max_steps), step);
}

/* First QP, from `qp` on, at which the picture would have (about) the wanted size. */
int find_qp(int bits, int16_t qp, int wanted, uint32_t step, int16_t min, int16_t max)
{
	if (wanted < bits)
		for (; qp < max && wanted < bits; qp++)
			bits = one_down(bits, step);
	else
		for (; qp > min && bits < wanted; qp--)
			bits = one_up(bits, step);
	return qp;
}

/*
 * The root of order `steps` of a ratio by Newton's method, from *step on, until it stands still or leaves
 * lo..hi. False if it did not come to an end.
 */
bool root_of_ratio(uint32_t ratio, int steps, uint32_t *step, int lo, int hi)
{
	int i, rounds;

	/* Rounding can make it alternate between two values; the original then never returns. */
	for (rounds = 0; rounds < 1000; rounds++) {
		uint32_t power = STEP_ONE, old = *step;

		for (i = 1; i < steps; i++)
			power = one_up(power, old);
		if (!power) {
			*step = hi;
			return true;
		}
		*step = ((steps - 1) * old + muldiv(ratio, STEP_ONE, power)) / steps;
		if (*step - old + 1 < 3 || (int)*step >= hi || (int)*step <= lo)
			return true;
	}
	return false;
}

/*
 * Step that explains two pictures of a type: the root of order |qp1 - qp0| of their size ratio.
 * Contradicting pictures (more bits at a higher QP) pull the step halfway to its lower limit.
 */
uint32_t learn_step(int bits0, uint16_t qp0, int bits1, uint16_t qp1, uint32_t step, int lo, int hi)
{
	int steps;
	uint32_t ratio;

	if (qp0 == qp1)
		return step;
	if (bits0 > bits1 && qp0 < qp1) {
		ratio = muldiv(bits0, STEP_ONE, bits1);
		steps = qp1 - qp0;
	} else if (bits0 < bits1 && qp0 > qp1) {
		ratio = muldiv(bits1, STEP_ONE, bits0);
		steps = qp0 - qp1;
	} else {
		return (int)(step + lo) / 2;
	}

	root_of_ratio(ratio, steps, &step, lo, hi);
	return (int)step < lo ? lo : (int)step >= hi ? hi : (int)step;
}
