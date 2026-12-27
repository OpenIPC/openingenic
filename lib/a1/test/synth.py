#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""synth.py SEED OUT.264|OUT.265

Writes a stream with valid headers and noise for slice data, for regs.py: it
has what the common encoders do not make. Only headers mean anything in it.
"""
import random
import sys


class Bits:
    def __init__(self):
        self.s = ''

    def u(self, n, v):
        self.s += format(v & ((1 << n) - 1), '0%db' % n) if n else ''

    def ue(self, v):
        n = (v + 1).bit_length()
        self.s += '0' * (n - 1) + format(v + 1, 'b')

    def se(self, v):
        self.ue(2 * v - 1 if v > 0 else -2 * v)

    def nal(self, tail=b''):
        s = self.s + '1'
        s += '0' * (-len(s) % 8)
        raw = int(s, 2).to_bytes(len(s) // 8, 'big') + tail
        out, zeros = bytearray(), 0
        for c in raw:
            if zeros > 1 and c < 4:
                out.append(3)
                zeros = 0
            out.append(c)
            zeros = zeros + 1 if not c else 0
        return b'\0\0\0\1' + bytes(out)


def noise():
    return bytes(random.randrange(1, 256) for _ in range(random.randrange(40, 200)))


def h264():
    r = random
    lists = lambda b: [r.random() < .7 and (b.u(1, 1), h264_list(b, 16 if i < 6 else 64))
                       or b.u(1, 0) for i in range(8)]
    num_bits, lsb_bits = r.randrange(4, 9), r.randrange(6, 12)
    poc_type, refs = r.randrange(3), r.randrange(2, 9)
    gaps = r.random() < .5
    cycle = [r.randrange(1, 5) * 2 for _ in range(r.randrange(1, 5))]
    b = Bits()
    b.u(8, 0x67), b.u(8, 100), b.u(8, 0), b.u(8, 40), b.ue(0)
    b.ue(1), b.ue(0), b.ue(0), b.u(1, 0)
    m = r.random() < .6
    b.u(1, m)
    if m:
        lists(b)
    b.ue(num_bits - 4), b.ue(poc_type)
    if poc_type == 0:
        b.ue(lsb_bits - 4)
    elif poc_type == 1:
        b.u(1, 0), b.se(-2), b.se(1), b.ue(len(cycle))
        for c in cycle:
            b.se(c)
    b.ue(refs), b.u(1, gaps)
    b.ue(21), b.ue(17), b.u(1, 1), b.u(1, 1), b.u(1, 0), b.u(1, 0)
    out = b.nal()
    b = Bits()
    cabac, bottom, redundant = r.random() < .5, r.random() < .5, r.random() < .5
    l0, l1 = r.randrange(refs), r.randrange(refs)
    b.u(8, 0x68), b.ue(0), b.ue(0), b.u(1, cabac), b.u(1, bottom), b.ue(0)
    b.ue(l0), b.ue(l1), b.u(1, 0), b.u(2, r.choice((0, 2)))
    b.se(r.randrange(-20, 20)), b.se(0), b.se(r.randrange(-12, 13))
    b.u(1, 1), b.u(1, r.random() < .5), b.u(1, redundant)
    b.u(1, 1)
    m = r.random() < .6
    b.u(1, m)
    if m:
        lists(b)
    b.se(r.randrange(-12, 13))
    out += b.nal()

    dpb, num, prev_ref, idr_id, order, slots = [], 0, True, 0, 0, 0
    for n in range(60):
        idr = n == 0 or n == 41
        ref = idr or r.random() < .75
        skip = 0
        if idr:
            num, order, dpb = 0, 0, []
        else:
            step = 1 if prev_ref else 0
            if gaps and n % 13 == 12:
                skip = r.randrange(1, 3)
            num = (num + step + skip) % (1 << num_bits)
            order += 1
        for i in range(skip):
            while len(dpb) >= refs:
                short = [d for d in dpb if d[0] == 's']
                if not short:
                    break
                dpb.remove(short[0])
            dpb.append(['s', (num - skip + i) % (1 << num_bits), True])
        real = [d for d in dpb if not d[2]]
        kind = 7 if idr or not real or skip else r.choice((5, 5, 6, 7))
        b = Bits()
        b.u(1, 0), b.u(2, 1 if ref else 0), b.u(5, 5 if idr else 1)
        b.ue(0), b.ue(kind), b.ue(0), b.u(num_bits, num)
        if idr:
            idr_id += 3
            b.ue(idr_id)
        if poc_type == 0:
            b.u(lsb_bits, order * 2)
            if bottom:
                b.se(r.randrange(-1, 3))
        elif poc_type == 1:
            b.se(0)
            if bottom:
                b.se(r.randrange(-1, 2))
        if redundant:
            b.ue(0)
        if kind == 6:
            b.u(1, 1)
        if kind != 7:
            b.u(1, 0)               # the PPS's number of entries
            b.u(1, 0)
            if kind == 6:
                b.u(1, 0)
        if ref:
            if idr:
                b.u(1, 0)
                long = r.random() < .5
                b.u(1, long)
                dpb = [['l', 0, False] if long else ['s', 0, False]]
                slots = 1 if long else 0
            else:
                order, num, slots = h264_marking(b, dpb, num, 1 << num_bits, refs,
                                                 order, slots)
        if cabac and kind != 7:
            b.ue(r.randrange(3))
        b.se(0), b.ue(1)
        out += b.nal(noise())
        prev_ref = ref
    return out


def h264_marking(b, dpb, num, size, refs, order, slots):
    """dpb is in decoding order; returns the state behind mmco 5"""
    r = random
    short = [d for d in dpb if d[0] == 's']
    longs = [d for d in dpb if d[0] == 'l']
    me = ['s', num, False]
    if r.random() < .45 and (short or not longs):
        b.u(1, 0)
        while len(dpb) >= refs:
            old = [d for d in dpb if d[0] == 's']
            if not old:
                break
            dpb.remove(old[0])
        # long ones may fill the buffer up: then one has to go
        if len(dpb) < refs:
            dpb.append(me)
        return order, num, slots
    b.u(1, 1)
    diff = lambda d: (num - d[1]) % size - 1
    if r.random() < .08:
        b.ue(5), b.ue(0)
        dpb[:] = [['s', 0, False]]
        return 0, 0, 0
    if r.random() < .4:
        slots = r.randrange(0, 3)
        b.ue(4), b.ue(slots)
        dpb[:] = [d for d in dpb if d[0] == 's' or d[1] < slots]
    good = [d for d in short if not d[2]]
    if good and slots and r.random() < .5:
        d = r.choice(good)
        idx = r.randrange(slots)
        b.ue(3), b.ue(diff(d)), b.ue(idx)
        dpb[:] = [x for x in dpb if x[:2] != ['l', idx]]
        d[0], d[1] = 'l', idx
    longs = [d for d in dpb if d[0] == 'l']
    if longs and r.random() < .3:
        d = r.choice(longs)
        b.ue(2), b.ue(d[1])
        dpb.remove(d)
    if slots and r.random() < .3:
        idx = r.randrange(slots)
        dpb[:] = [x for x in dpb if x[:2] != ['l', idx]]
        me = ['l', idx, False]
    while len(dpb) >= refs:
        short = [d for d in dpb if d[0] == 's']
        if short:
            b.ue(1), b.ue(diff(short[0]))
            dpb.remove(short[0])
        else:
            b.ue(2), b.ue(dpb[0][1])
            dpb.remove(dpb[0])
    if me[0] == 'l':
        b.ue(6), b.ue(me[1])
    b.ue(0)
    dpb.append(me)
    return order, num, slots


def h264_list(b, n):
    last = 8
    if random.random() < .2:
        b.se(-8)                    # the default list
        return True
    stop = random.randrange(2, n + 1)
    for i in range(n):
        if i == stop:
            b.se(-last if last <= 128 else 256 - last)
            break
        val = random.randrange(4, 90)
        b.se(val - last)
        last = val
    return True


def h265_lists(b):
    r = random
    for size in range(4):
        for m in range(0, 6, 3 if size == 3 else 1):
            how = r.random()
            if how < .3:
                b.u(1, 0), b.ue(r.randrange(m // (3 if size == 3 else 1) + 1))
                continue
            b.u(1, 1)
            last = 8
            if size > 1:
                last = r.randrange(4, 90)
                b.se(last - 8)
            for _ in range(16 if not size else 64):
                val = r.randrange(4, 90)
                b.se(val - last)
                last = val


def h265():
    r = random
    lsb_bits = r.randrange(5, 9)
    flag = lambda: r.random() < .5
    w, h = r.choice(((352, 288), (360, 200), (640, 360), (416, 240)))
    amp, sao, pcm, longs, mvp, smooth = [flag() for _ in range(6)]
    b = Bits()

    def ptl():
        b.u(2, 0), b.u(1, 0), b.u(5, 1), b.u(32, 0x60000000), b.u(4, 9)
        b.u(43, 0), b.u(1, 0), b.u(8, 120)

    b.u(16, 0x4001), b.u(4, 0), b.u(2, 3), b.u(6, 0), b.u(3, 0), b.u(1, 1)
    b.u(16, 0xffff), ptl(), b.u(1, 1), b.ue(8), b.ue(0), b.ue(0)
    b.u(6, 0), b.ue(0), b.u(1, 0), b.u(1, 0)
    out = b.nal()

    b = Bits()
    b.u(16, 0x4201), b.u(4, 0), b.u(3, 0), b.u(1, 1), ptl()
    b.ue(0), b.ue(1), b.ue(w), b.ue(h), b.u(1, 0), b.ue(0), b.ue(0)
    b.ue(lsb_bits - 4), b.u(1, 1), b.ue(8), b.ue(0), b.ue(0)
    ctb = r.randrange(4, 7)
    b.ue(0), b.ue(ctb - 3), b.ue(0), b.ue(min(ctb, 5) - 2)
    b.ue(r.randrange(3)), b.ue(r.randrange(3))
    lists = flag()
    b.u(1, lists)
    if lists:
        own = flag()
        b.u(1, own)
        if own:
            h265_lists(b)
    b.u(1, amp), b.u(1, sao), b.u(1, pcm)
    if pcm:
        b.u(4, r.randrange(8)), b.u(4, r.randrange(8)), b.ue(0)
        b.ue(r.randrange(min(ctb, 5) - 3 + 1)), b.u(1, flag())
    # sets of the SPS: a plain one, then ones predicted from it
    sets = [([-1, -2, -4], [])]
    num_sets = r.randrange(1, 5)
    b.ue(num_sets)
    b.ue(3), b.ue(0)
    for d in (0, 0, 1):
        b.ue(d), b.u(1, 1)
    for i in range(1, num_sets):
        b.u(1, 1)
        sets.append(h265_predict(b, sets[-1]))
    b.u(1, longs)
    sps_longs = []
    if longs:
        sps_longs = [(r.randrange(1 << lsb_bits), 1) for _ in range(r.randrange(3))]
        b.ue(len(sps_longs))
        for v, u in sps_longs:
            b.u(lsb_bits, v), b.u(1, u)
    b.u(1, mvp), b.u(1, smooth), b.u(1, 0), b.u(1, 0)
    out += b.nal()

    b = Bits()
    extra, output, rows = r.randrange(3), flag(), r.randrange(1, 4)
    cols, even = r.randrange(1, 4), flag()
    # what the picture has at least, for tiles of one block and a rest
    if ctb == 6 and w < 600:
        cols = min(cols, 2)
    b.u(16, 0x4401), b.ue(0), b.ue(0), b.u(1, flag()), b.u(1, output)
    b.u(3, extra), b.u(1, flag()), b.u(1, flag())
    l0 = r.randrange(4)
    b.ue(l0), b.ue(r.randrange(4)), b.se(r.randrange(-20, 20)), b.u(1, flag())
    b.u(1, 0)
    qpd = flag()
    b.u(1, qpd)
    if qpd:
        b.ue(r.randrange(ctb - 2))
    b.se(r.randrange(-12, 13)), b.se(r.randrange(-12, 13)), b.u(1, flag())
    b.u(1, 0), b.u(1, 0), b.u(1, flag())
    tiles = rows > 1 or cols > 1
    b.u(1, tiles), b.u(1, 0)
    if tiles:
        b.ue(cols - 1), b.ue(rows - 1), b.u(1, even)
        if not even:
            for _ in range(cols - 1 + rows - 1):
                b.ue(r.randrange(2) if ctb < 6 else 0)
        b.u(1, flag())
    b.u(1, flag())
    b.u(1, 1), b.u(1, flag())
    off = flag()
    b.u(1, off)
    if not off:
        b.se(r.randrange(-6, 7)), b.se(r.randrange(-6, 7))
    own = lists and flag()
    b.u(1, own)
    if own:
        h265_lists(b)
    b.u(1, 0), b.ue(r.randrange(ctb - 1)), b.u(1, 0), b.u(1, 0)
    out += b.nal()

    dpb, old, poc = set(), set(), 0       # old: those that became long-term
    size = 1 << lsb_bits
    for n in range(50):
        idr = n in (0, 31)
        poc = 0 if idr else poc + 1
        b = Bits()
        b.u(16, 0x2601 if idr else 0x0201), b.u(1, 1)
        if idr:
            b.u(1, 0)
        b.ue(0), b.u(extra, 0), b.ue(2 if idr else 1)
        if output:
            b.u(1, 1)
        if idr:
            dpb, old = set(), set()
        else:
            b.u(lsb_bits, poc)
            fits = [i for i, s in enumerate(sets)
                    if all(poc + d in dpb - old for d in s[0]) and not s[1]]
            if fits and flag():
                pick = r.choice(fits)
                keep = {poc + d for d in sets[pick][0]}
                b.u(1, 1)
                if num_sets > 1:
                    b.u((num_sets - 1).bit_length(), pick)
            else:
                b.u(1, 0), b.u(1, 0)
                near = [p for p in sorted(dpb - old, reverse=True) if poc - p < 9]
                keep = {p for p in near if p == poc - 1 or flag()}
                keep = set(sorted(keep, reverse=True)[:4])
                b.ue(len(keep)), b.ue(0)
                last = poc
                for p in sorted(keep, reverse=True):
                    b.ue(last - p - 1), b.u(1, p == poc - 1 or flag())
                    last = p
            if longs:
                rest = [p for p in dpb - keep if poc - p < 6 * size]
                pick = r.sample(rest, min(len(rest), r.randrange(4)))
                # by the distance's high part, as the header wants it
                pick.sort(key=lambda p: poc // size - p // size)
                if sps_longs:
                    b.ue(0)
                b.ue(len(pick))
                cycle = 0
                for p in pick:
                    b.u(lsb_bits, p), b.u(1, flag())
                    dist = poc // size - p // size
                    b.u(1, 1), b.ue(dist - cycle)
                    cycle = dist
                keep |= set(pick)
                old = set(pick)
            dpb = keep
            if mvp:
                b.u(1, 1)
        # the rest of the header is not looked at by the decoder library
        out += b.nal(noise())
        dpb.add(poc)
    return out


def h265_predict(b, ref):
    """negative distances only"""
    r = random
    b.u(1, 1), b.ue(0)
    out = []
    for d in ref[0] + [0]:
        used = r.random() < .7
        b.u(1, used)
        keep = used
        if not used:
            keep = r.random() < .5
            b.u(1, keep)
        if keep:
            out.append(d - 1)
    return sorted(out, reverse=True), []


if __name__ == '__main__':
    random.seed(int(sys.argv[1]))
    data = h264() if sys.argv[2].endswith('264') else h265()
    open(sys.argv[2], 'wb').write(data)
