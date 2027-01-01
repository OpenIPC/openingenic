/*
 * Decoder buffer model (HRD / CPB, "leaky bucket").
 *
 * Two clocks at 90 kHz are advanced per picture: `ready`, when its last bit has arrived at the
 * maximal bit rate, and `removal`, when the decoder takes it. Remainders are kept as fractions, so no
 * error adds up. removal - ready is the buffer level in ticks: negative means underflow, the picture
 * is too big; with a constant bit rate more than `size` bits means overflow, filler is needed. In VBR
 * the transfer pauses while the buffer is full.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

/*
 * T31 and T41 let an underflow grow for ever: after a minute of a scene that is too much even at the
 * largest QP they stay at that QP for minutes. Beyond this debt it is dropped, as the T40 always does.
 */
#define DEBT_MAX (3 * TICKS)

/* Ticks a picture is sent; bounded, so that the sums stay in 32 bits with a huge picture at a tiny rate, too. */
static uint32_t transfer_ticks(uint64_t transfer, uint32_t bitrate)
{
	uint64_t ticks = transfer / bitrate;

	return ticks < 0x70000000 ? ticks : 0x70000000;
}

void hrd_init(struct hrd *h, uint32_t size, uint32_t delay, uint32_t clk, uint32_t timescale, uint32_t bitrate,
	      bool cbr, bool allow_underflow)
{
	h->size = size;
	h->delay = delay;
	h->clk = clk;
	h->timescale = timescale;
	h->bitrate = bitrate;
	h->cbr = cbr;
	h->allow_underflow = allow_underflow;
	h->ready = h->ready_rem = 0;
	h->removal = delay;
	h->removal_rem = 0;
	h->seconds = 0;
	h->total_bits = 0;
	h->pictures = 0;
	h->idle = 0;
}

/* New rates: the level in bits stays. */
void hrd_change(struct hrd *h, uint32_t clk, uint32_t timescale, uint32_t bitrate)
{
	uint64_t removed = (uint64_t)h->removal * h->bitrate;
	uint64_t received = (uint64_t)h->ready * h->bitrate;
	uint32_t removed_t = removed / bitrate, received_t = received / bitrate;
	uint32_t frac;

	if (h->removal + received_t < removed_t)
		h->removal = removed_t - received_t;

	frac = h->ready_rem - muldiv(h->bitrate, h->removal_rem, h->timescale) + bitrate + (uint32_t)(received % bitrate)
	     + muldiv(bitrate, h->removal_rem, h->timescale) - (uint32_t)(removed % bitrate);
	h->ready = received_t - 1 - removed_t + frac / bitrate + h->removal;
	h->ready_rem = frac % bitrate;

	if (h->timescale != timescale) {
		uint32_t rem = muldiv(h->removal_rem, timescale, h->timescale);

		h->removal += rem / timescale;
		h->removal_rem = rem % timescale;
	}
	h->timescale = timescale;
	h->bitrate = bitrate;
	h->clk = clk;
	if (RC_T41) {		/* and VBR's account of the past starts again */
		h->total_bits = 0;
		h->pictures = 0;
		h->idle = 0;
	}
}

/* What happens if a picture of `bits` follows: -1 underflow, 0 fine, > 0 bytes of filler. */
int hrd_check(const struct hrd *h, uint32_t bits)
{
	uint64_t transfer = (uint64_t)bits * TICKS, period = (uint64_t)h->clk * TICKS;
	uint32_t ready = h->ready, rem = h->ready_rem + (uint32_t)(transfer % h->bitrate);
	uint32_t next_rem, time_left, frac;
	int64_t level;

	if (!h->cbr && ready < h->removal - h->delay)
		ready = h->removal - h->delay;
	ready += rem / h->bitrate + transfer_ticks(transfer, h->bitrate);
	rem %= h->bitrate;

	/* products of 32 bits, as the original: the tie is decided by the low half only */
	if (ready > h->removal || (ready == h->removal && rem * h->timescale > h->bitrate * h->removal_rem))
		return -1;
	if (!h->cbr || h->size >= INT32_MAX)	/* no filler for a buffer beyond what an int holds */
		return 0;

	next_rem = h->removal_rem + (uint32_t)(period % h->timescale);
	time_left = h->removal - ready + (uint32_t)(period / h->timescale) + next_rem / h->timescale;
	frac = muldiv(next_rem % h->timescale, h->bitrate, h->timescale) - rem;
	level = RC_T41 ? (int64_t)((int)frac / (int)TICKS) : frac / TICKS;	/* the older ones have a negative one wrong */
	level += (uint64_t)h->bitrate * time_left / TICKS;
	return level <= h->size ? 0 : to_int((level - h->size + 7) >> 3);
}

void hrd_add(struct hrd *h, uint32_t bits)
{
	uint64_t transfer = (uint64_t)bits * TICKS, period = (uint64_t)h->clk * TICKS;
	uint32_t ready = h->ready, removal = h->removal, rem, first, secs = 0, next, full;
	uint32_t ticks = transfer_ticks(transfer, h->bitrate);

	if (!h->cbr && ready < removal - h->delay) {
		h->idle += removal - h->delay - ready;
		ready = removal - h->delay;
	}
	rem = h->ready_rem + (uint32_t)(transfer % h->bitrate);
	ready += rem / h->bitrate + ticks;
	h->ready_rem = rem % h->bitrate;
	rem = h->removal_rem + (uint32_t)(period % h->timescale);
	removal += rem / h->timescale + (uint32_t)(period / h->timescale);
	h->removal_rem = rem % h->timescale;

	first = ready < removal ? ready : removal;
	if (first > h->delay)
		secs = (first - h->delay) / TICKS;	/* keep the numbers small */
	h->ready = ready - secs * TICKS;
	h->removal = removal - secs * TICKS;
	h->seconds += secs;
	h->pictures++;
	h->total_bits += bits;

	/* late removal; T31 (no mode uses this) and T40 (capped quality) forget the seconds */
	if (!h->allow_underflow && (h->removal < h->ready ||
	    (h->removal == h->ready && h->bitrate * h->removal_rem < h->ready_rem * h->timescale))) {
		h->removal = RC_T41 ? h->ready : ready;
		h->removal_rem = h->ready_rem;
	}

	/*
	 * Time for another picture of this size; T40 forgets the seconds here, too. After a picture larger than
	 * the buffer not more than it holds: CBR would fill the rest with filler and lower the QP, again and again.
	 */
	if (RC_T40 || (h->ready > h->removal && h->ready - h->removal > DEBT_MAX)) {
		rem = h->ready_rem + (uint32_t)(transfer % h->bitrate);
		next = (RC_T40 ? ready : h->ready) + rem / h->bitrate + ticks;
		rem %= h->bitrate;
		if (h->removal < next || (h->removal == next && h->bitrate * h->removal_rem < h->timescale * rem)) {
			h->removal = next;
			h->removal_rem = muldiv(h->timescale, rem, h->bitrate);
			full = (uint64_t)h->size * TICKS / h->bitrate;
			if (ticks > full && h->removal - h->ready > full)
				h->removal = h->ready + full;
		}
	}
}

/* Bits in the buffer when the next picture is removed, negative after an underflow. */
int hrd_level(const struct hrd *h)
{
	uint32_t ready = h->ready, removal = h->removal;
	int rem = h->ready_rem, removal_rem = muldiv(h->removal_rem, h->bitrate, h->timescale);

	if (!h->cbr && ready < removal - h->delay) {
		ready = removal - h->delay;
		/* T31 and T40 take the ticks for the fraction */
		rem = RC_T41 ? removal_rem : (int)muldiv(h->bitrate, removal, h->timescale);
	}
	if (ready > removal || (ready == removal && (uint32_t)rem * h->timescale > h->removal_rem * h->bitrate))
		return to_int(-(int64_t)((uint64_t)(ready - removal) * h->bitrate / TICKS) - (rem - removal_rem) / (int)TICKS);
	return to_int((removal_rem - rem) / (int)TICKS + (int64_t)((uint64_t)(removal - ready) * h->bitrate / TICKS));
}

/* The same in ticks. */
int hrd_margin(const struct hrd *h)
{
	return h->removal - h->ready - (h->removal_rem * h->bitrate < h->ready_rem * h->timescale);
}
