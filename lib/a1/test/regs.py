#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""regs.py FUZZ-HOST STREAM...

Checks every register and table byte that the library programs. What they
should be is worked out here a second time, from ffmpeg's trace_headers and
the standards, and put into the registers by the field list in fields.txt.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REGS = 437
# of the table that libavcodec 62 and Linux' hantro_h264.c have
CABAC = '7991ccd7693903b8a8653d161498cde6f837cb24f2d639d29c3e8d8524c9e646'
NONE = -(1 << 31)


def load_fields():
    out = {'h264': {}, 'h265': {}}
    for line in open(os.path.join(HERE, 'fields.txt')):
        if line[0] != '#':
            codec, name, reg, low, width = line.split()
            out[codec][name] = (int(reg), int(low), int(width))
    return out


FIELDS = load_fields()


class Nal:
    def __init__(self, title):
        self.title = title
        self.items = []

    def get(self, name, default=0):
        for pos, n, bits, val in self.items:
            if n == name:
                return val
        return default

    def has(self, name):
        return any(n == name for _, n, _, _ in self.items)

    def pos(self, name):
        """where the element starts, None without it"""
        for pos, n, bits, val in self.items:
            if n == name:
                return pos
        return None

    def end(self, name):
        for pos, n, bits, val in self.items:
            if n == name:
                return pos + bits
        return None

    def after(self, name):
        """the elements behind the first `name`"""
        for i, it in enumerate(self.items):
            if it[1] == name:
                return self.items[i + 1:]
        return []


def trace(path, codec):
    fmt = 'h264' if codec == 'h264' else 'hevc'
    err = subprocess.run(['ffmpeg', '-hide_banner', '-f', fmt, '-i', path,
                          '-c', 'copy', '-bsf:v', 'trace_headers', '-f',
                          'null', '-'], capture_output=True).stderr.decode()
    nals, started = [], False
    for line in err.split('\n'):
        m = re.match(r'\[trace_headers @ [0-9a-fx]+\] (.*)', line)
        if not m:
            continue
        text = m[1]
        if text.startswith('Packet:'):
            started = True
            continue
        if not started:
            continue
        m = re.match(r'(\d+)\s+(\S+)\s+([01]+|\S+) = (-?\d+)$', text)
        if m:
            nals[-1].items.append((int(m[1]), m[2], len(m[3]), int(m[4])))
        elif re.match(r'[A-Z]', text):
            nals.append(Nal(text))
    return nals


def zigzag(n):
    out = []
    for s in range(2 * n - 1):
        d = [(s - x, x) for x in range(n) if 0 <= s - x < n]
        out += d[::-1] if s % 2 else d
    return out  # (row, column)


def diagonal(n):
    return [(s - x, x) for s in range(2 * n - 1) for x in range(n)
            if 0 <= s - x < n]


# ---- H.264

DEFAULT4 = [[6, 13, 20, 28, 13, 20, 28, 32, 20, 28, 32, 37, 28, 32, 37, 42],
            [10, 14, 20, 24, 14, 20, 24, 27, 20, 24, 27, 30, 24, 27, 30, 34]]
DEFAULT8 = [[6, 10, 13, 16, 18, 23, 25, 27, 10, 11, 16, 18, 23, 25, 27, 29,
             13, 16, 18, 23, 25, 27, 29, 31, 16, 18, 23, 25, 27, 29, 31, 33,
             18, 23, 25, 27, 29, 31, 33, 36, 23, 25, 27, 29, 31, 33, 36, 38,
             25, 27, 29, 31, 33, 36, 38, 40, 27, 29, 31, 33, 36, 38, 40, 42],
            [9, 13, 15, 17, 19, 21, 22, 24, 13, 13, 17, 19, 21, 22, 24, 25,
             15, 17, 19, 21, 22, 24, 25, 27, 17, 19, 21, 22, 24, 25, 27, 28,
             19, 21, 22, 24, 25, 27, 28, 30, 21, 22, 24, 25, 27, 28, 30, 32,
             22, 24, 25, 27, 28, 30, 32, 33, 24, 25, 27, 28, 30, 32, 33, 35]]


def h264_lists(nal, prefix, fallback):
    """raster lists as the parameter set gives them, None if it has none"""
    if not nal or not nal.get(prefix + '_scaling_matrix_present_flag'):
        return None
    flag = prefix + '_scaling_list_present_flag'
    coded, cur = {}, None
    for pos, name, bits, val in nal.items:
        base = name.split('[')[0]
        if base == flag:
            cur = coded.setdefault(int(name.split('[')[1][:-1]), [])
            if not val:
                coded[len(coded) - 1] = None
        elif base == 'delta_scale':
            cur.append(val)
        elif cur is not None and coded and base not in (flag, 'delta_scale'):
            break
    out = []
    for i in range(8):
        size = 4 if i < 6 else 8
        deltas = coded.get(i)
        if deltas is None:
            out.append(out[i - 1] if i in (1, 2, 4, 5) else
                       fallback[0 if i == 0 else 3 if i == 3 else i])
            continue
        vals, last, nxt = [], 8, 8
        it = iter(deltas)
        for k in range(size * size):
            if nxt:
                nxt = (last + next(it) + 256) % 256
                if k == 0 and nxt == 0:
                    break
            last = nxt or last
            vals.append(last)
        if not vals:
            out.append(DEFAULT4[i // 3] if i < 6 else DEFAULT8[i - 6])
            continue
        raster = [0] * (size * size)
        for v, (y, x) in zip(vals, zigzag(size)):
            raster[y * size + x] = v
        out.append(raster)
    return out


class Pic:
    def __init__(self, **kw):
        self.long = False
        self.missing = False
        self.surface = None
        self.__dict__.update(kw)


class H264Dpb:
    """reference marking and the initial lists, frames only"""
    def __init__(self):
        self.refs = []
        self.prev_ref_num = self.prev_num = self.prev_offset = 0
        self.prev_msb = self.prev_lsb = 0
        self.mmco5 = False

    def poc(self, sps, h):
        idr = h['idr']
        if sps['poc_type'] == 0:
            size = 1 << sps['lsb_bits']
            if idr:
                self.prev_msb = self.prev_lsb = 0
            msb, lsb = self.prev_msb, h['lsb']
            if lsb < self.prev_lsb and self.prev_lsb - lsb >= size // 2:
                msb += size
            elif lsb > self.prev_lsb and lsb - self.prev_lsb > size // 2:
                msb -= size
            if h['ref_idc']:
                self.prev_msb, self.prev_lsb = msb, lsb
            return msb + lsb, msb + lsb + h['delta_bottom']
        if idr:
            off = 0
        else:
            off = 0 if self.mmco5 else self.prev_offset
            if self.prev_num > h['frame_num']:
                off += 1 << sps['num_bits']
        self.prev_offset = off
        if sps['poc_type'] == 2:
            poc = 0 if idr else 2 * (off + h['frame_num']) - (not h['ref_idc'])
            return poc, poc
        cyc = sps['cycle']
        n = off + h['frame_num'] if cyc else 0
        if not h['ref_idc'] and n > 0:
            n -= 1
        poc = 0
        if n > 0:
            poc = (n - 1) // len(cyc) * sum(cyc)
            poc += sum(cyc[:(n - 1) % len(cyc) + 1])
        if not h['ref_idc']:
            poc += sps['non_ref']
        top = poc + h['delta'][0]
        return top, top + sps['top_to_bottom'] + h['delta'][1]

    def wrap(self, sps, num):
        for p in self.refs:
            p.wrap = p.num - ((1 << sps['num_bits']) if p.num > num else 0)

    def slide(self, sps, num):
        self.wrap(sps, num)
        while len(self.refs) >= max(sps['num_refs'], 1):
            short = [p for p in self.refs if not p.long]
            if not short:
                break
            self.refs.remove(min(short, key=lambda p: p.wrap))

    def begin(self, sps, h):
        """returns (top, bottom, P list, B lists as entries of it)"""
        if h['idr']:
            self.refs = []
        elif h['frame_num'] != self.prev_ref_num:
            size = 1 << sps['num_bits']
            num = (self.prev_ref_num + 1) % size
            while num != h['frame_num']:
                self.slide(sps, num)
                self.refs.append(Pic(num=num, top=NONE, bottom=NONE, poc=NONE,
                                     missing=True))
                if num < self.prev_num:
                    self.prev_offset += size
                self.prev_num = self.prev_ref_num = num
                num = (num + 1) % size
        top, bottom = self.poc(sps, h)
        cur = min(top, bottom)
        self.wrap(sps, h['frame_num'])
        p = sorted((r for r in self.refs if not r.long), key=lambda r: -r.wrap)
        p += sorted((r for r in self.refs if r.long), key=lambda r: r.idx)
        short = [r for r in p if not r.long and not r.missing]
        before = sorted((r for r in short if r.poc <= cur), key=lambda r: -r.poc)
        behind = sorted((r for r in short if r.poc > cur), key=lambda r: r.poc)
        longs = [r for r in p if r.long]
        l0, l1 = before + behind + longs, behind + before + longs
        if len(l1) > 1 and l0 == l1:
            l1[0], l1[1] = l1[1], l1[0]
        return top, bottom, p, [p.index(r) for r in l0], [p.index(r) for r in l1]

    def finish(self, sps, h, top, bottom, surface=None):
        self.mmco5 = False
        self.prev_num = h['frame_num']
        if not h['ref_idc']:
            return
        self.prev_ref_num = h['frame_num']
        pic = Pic(num=h['frame_num'], top=top, bottom=bottom,
                  poc=min(top, bottom), surface=surface)
        if h['idr']:
            if h['long_idr']:
                pic.long, pic.idx = True, 0
        elif h['mmco'] is None:
            self.slide(sps, h['frame_num'])
        else:
            for op in h['mmco']:
                self.apply(sps, h, pic, op)
        if self.mmco5:
            pic.num = 0
            pic.top, pic.bottom = top - pic.poc, bottom - pic.poc
            pic.poc = 0
            self.prev_num = self.prev_ref_num = 0
            self.prev_offset = self.prev_msb = 0
            self.prev_lsb = pic.top
        self.refs.append(pic)

    def apply(self, sps, h, pic, op):
        drop = lambda cond: setattr(self, 'refs',
                                    [r for r in self.refs if not cond(r)])
        self.wrap(sps, h['frame_num'])
        if op[0] in (1, 3):
            want = h['frame_num'] - op[1] - 1
            hit = [r for r in self.refs if not r.long and r.wrap == want]
            if not hit:
                return
            if op[0] == 1:
                self.refs.remove(hit[0])
            else:
                drop(lambda r: r.long and r.idx == op[2])
                hit[0].long, hit[0].idx = True, op[2]
        elif op[0] == 2:
            drop(lambda r: r.long and r.idx == op[1])
        elif op[0] == 4:
            drop(lambda r: r.long and r.idx >= op[1])
        elif op[0] == 5:
            self.refs = []
            self.mmco5 = True
        elif op[0] == 6:
            drop(lambda r: r.long and r.idx == op[1])
            pic.long, pic.idx = True, op[1]


def h264_sps(n):
    return {
        'nal': n, 'num_bits': n.get('log2_max_frame_num_minus4') + 4,
        'poc_type': n.get('pic_order_cnt_type'),
        'lsb_bits': n.get('log2_max_pic_order_cnt_lsb_minus4') + 4,
        'non_ref': n.get('offset_for_non_ref_pic'),
        'top_to_bottom': n.get('offset_for_top_to_bottom_field'),
        'cycle': [v for _, name, _, v in n.items
                  if name.startswith('offset_for_ref_frame')],
        'num_refs': n.get('max_num_ref_frames'),
        'w': n.get('pic_width_in_mbs_minus1') + 1,
        'h': n.get('pic_height_in_map_units_minus1') + 1,
    }


def h264_slice(n):
    mmco = None
    if n.get('adaptive_ref_pic_marking_mode_flag'):
        mmco = []
        for _, name, _, val in n.after('adaptive_ref_pic_marking_mode_flag'):
            name = name.split('[')[0]
            if name == 'memory_management_control_operation':
                if not val:
                    break
                mmco.append([val])
            else:
                mmco[-1].append(val)
    return {
        'idr': n.get('nal_unit_type') == 5, 'ref_idc': n.get('nal_ref_idc'),
        'frame_num': n.get('frame_num'), 'lsb': n.get('pic_order_cnt_lsb'),
        'delta_bottom': n.get('delta_pic_order_cnt_bottom'),
        'delta': [n.get('delta_pic_order_cnt[0]'),
                  n.get('delta_pic_order_cnt[1]')],
        'long_idr': n.get('long_term_reference_flag'), 'mmco': mmco,
    }


def up(x, a):
    return (x + a - 1) // a * a


class Checker:
    def __init__(self, codec):
        self.codec = codec
        self.table = FIELDS[codec]
        self.bad = 0

    def fail(self, text):
        self.bad += 1
        if self.bad <= 12:
            print('  ' + text)

    def field(self, regs, name):
        reg, low, width = self.table[name]
        return regs[reg] >> low & ((1 << width) - 1)

    def compare(self, n, regs, want):
        """all of the fields, and nothing outside of them"""
        image = [0] * REGS
        image[1] = 1
        for name, val in want.items():
            reg, low, width = self.table[name]
            val &= (1 << width) - 1
            image[reg] |= val << low
            got = self.field(regs, name)
            if got != val:
                self.fail('picture %d: %s is %#x, not %#x' % (n, name, got, val))
        for i in range(REGS):
            if image[i] != regs[i]:
                self.fail('picture %d: swreg%d is %#x, not %#x' %
                          (n, i, regs[i], image[i]))

    def common(self, regs, w, h, vis_w):
        """addresses are taken over, their relations are checked elsewhere"""
        stride = up(vis_w, 64)
        keep = ('STREAM_BASE_LSB', 'STREAM_LEN', 'STRM_BUFFER_LEN',
                'PP_OUT_LU_BASE_U_LSB')
        want = {k: self.field(regs, k) for k in keep}
        want.update({
            'DEC_CLK_GATE_E': 1, 'DEC_OUT_EC_BYPASS': 1, 'START_CODE_E': 1,
            'APF_THRESHOLD': 1, 'DEC_BUSWIDTH': 2, 'DEC_MAX_BURST': 16,
            'MAX_READS': 64, 'MAX_WRITES': 64, 'BUFFER_EMPTY_INT_E': 1,
            'DEC_AXI_RD_ID': 0, 'TIMEOUT_CYCLES': 0x5000000,
            'TIMEOUT_OVERRIDE_E': 1, 'EXT_TIMEOUT_CYCLES': 0x5000000,
            'EXT_TIMEOUT_OVERRIDE_E': 1, 'STRM_START_BIT': 0,
            'PIC_WIDTH_4X4': w // 4, 'PIC_HEIGHT_4X4': h // 4,
            'PP_OUT_Y_STRIDE': stride, 'PP_OUT_C_STRIDE': stride,
            'PP_OUT_CH_BASE_U_LSB': want['PP_OUT_LU_BASE_U_LSB'] + stride * h,
        })
        pp = {'PP_OUT_E_U': 1, 'PP_IN_FORMAT_U': 1, 'PP_OUT_FORMAT_U': 0,
              'PP_IN_WIDTH_U': vis_w // 2, 'PP_IN_HEIGHT_U': h // 2,
              'PP_RATIO_X': 1, 'PP_RATIO_Y': 1,
              'PP_OUT_WIDTH_U': vis_w, 'PP_OUT_HEIGHT_U': h}
        for name in pp:
            self.table.setdefault(name, FIELDS['h265'][name])
        want.update(pp)
        return want


def check_h264(nals, runs, ck):
    spss, ppss, dpb, n = {}, {}, H264Dpb(), 0
    scale = lambda l: b''.join(struct.pack('<I', int.from_bytes(l[i:i + 4], 'big'))
                               for i in range(0, len(l), 4))
    for nal in nals:
        if nal.title.startswith('Sequence Parameter'):
            spss[nal.get('seq_parameter_set_id')] = nal
        elif nal.title.startswith('Picture Parameter'):
            ppss[nal.get('pic_parameter_set_id')] = nal
        if not nal.title.startswith('Slice') or nal.get('first_mb_in_slice'):
            continue
        if n >= len(runs):
            n += 1
            continue
        regs, tables = runs[n]
        pps = ppss[nal.get('pic_parameter_set_id')]
        sps = h264_sps(spss[pps.get('seq_parameter_set_id')])
        h = h264_slice(nal)
        top, bottom, refs, l0, l1 = dpb.begin(sps, h)
        w, hh = sps['w'] * 16, sps['h'] * 16
        crop = 2 * sps['nal'].get('frame_crop_right_offset')
        want = ck.common(regs, w, hh, w - crop)

        poc_end = nal.pos('redundant_pic_cnt')
        if poc_end is None:
            after = {'pic_order_cnt_lsb', 'delta_pic_order_cnt_bottom',
                     'delta_pic_order_cnt[0]', 'delta_pic_order_cnt[1]'}
            poc_bits = sum(b for _, x, b, _ in nal.items if x in after)
        else:
            poc_bits = poc_end - (nal.end('idr_pic_id') if h['idr'] else
                                  nal.end('frame_num'))
        mark = 0
        if h['ref_idc']:
            first = ('no_output_of_prior_pics_flag' if h['idr'] else
                     'adaptive_ref_pic_marking_mode_flag')
            last = nal.pos('cabac_init_idc')
            mark = (last if last is not None else nal.pos('slice_qp_delta')) - \
                nal.pos(first)

        stride = w * 4
        luma = up(stride * hh // 4, 128)
        mv = up(luma + stride * hh // 8, 128) + 128
        cur = ck.field(regs, 'DEC_OUT_YBASE_LSB')
        want.update({
            'DEC_MODE': 15, 'DEC_TAB_SWAP': 3, 'TILED_REFS_E': 1,
            'LIST_E': 1, 'PICORD_COUNT_E': 1, 'PIC_TOPFIELD_E': 1,
            'WRITE_MVS_E': h['ref_idc'] != 0,
            'PRED_BC_TAP_0_0': 1, 'PRED_BC_TAP_0_1': -5, 'PRED_BC_TAP_0_2': 20,
            'MIN_CB_SIZE': 3, 'MAX_CB_SIZE': 4, 'PIC_WIDTH_IN_CBS': w // 8,
            'PIC_HEIGHT_IN_CBS': hh // 8,
            'REF_FRAMES': max(1, sps['num_refs']),
            'FRAMENUM_LEN': sps['num_bits'], 'FRAMENUM': h['frame_num'],
            'DIR_8X8_INFER_E': sps['nal'].get('direct_8x8_inference_flag'),
            'PPS_ID': nal.get('pic_parameter_set_id'),
            'CABAC_E': pps.get('entropy_coding_mode_flag'),
            'REFIDX0_ACTIVE': pps.get('num_ref_idx_l0_default_active_minus1') + 1,
            'REFIDX1_ACTIVE': pps.get('num_ref_idx_l1_default_active_minus1') + 1,
            'WEIGHT_PRED_E': pps.get('weighted_pred_flag'),
            'WEIGHT_BIPR_IDC': pps.get('weighted_bipred_idc'),
            'INIT_QP': 26 + pps.get('pic_init_qp_minus26'),
            'CH_QP_OFFSET': pps.get('chroma_qp_index_offset'),
            'CH_QP_OFFSET2': pps.get('second_chroma_qp_index_offset',
                                     pps.get('chroma_qp_index_offset')),
            'FILT_CTRL_PRES': pps.get('deblocking_filter_control_present_flag'),
            'CONST_INTRA_E': pps.get('constrained_intra_pred_flag'),
            'RDPIC_CNT_PRES': pps.get('redundant_pic_cnt_present_flag'),
            'TRANSFORM_8X8_E': pps.get('transform_8x8_mode_flag'),
            'IDR_PIC_E': h['idr'], 'IDR_PIC_ID_H10': nal.get('idr_pic_id'),
            'POC_LENGTH': poc_bits, 'REFPIC_MK_LEN': mark,
            'QTABLE_BASE_LSB': ck.field(regs, 'QTABLE_BASE_LSB'),
            'DEC_OUT_Y_STRIDE': stride, 'DEC_OUT_C_STRIDE': stride,
            'DEC_OUT_YBASE_LSB': cur, 'DEC_OUT_CBASE_LSB': cur + luma,
            'DEC_OUT_DBASE_LSB': cur + mv,
        })
        want['REFER_VALID_E'] = sum(1 << 31 - i for i in range(len(refs)))
        want['REFER_LTERM_E'] = sum(1 << 31 - i for i, r in enumerate(refs)
                                    if r.long)
        real = [r.surface for r in refs if r.surface is not None]
        for i in range(16):
            r = refs[i] if i < len(refs) else None
            base = cur if not r else r.surface
            if r and base is None:
                base = real[-1] if real else cur
            closer = bool(r) and not r.missing and \
                abs(r.top - top) < abs(r.bottom - top)
            want['REFER%d_YBASE_LSB' % i] = base + closer
            want['REFER%d_CBASE_LSB' % i] = base + luma + closer
            want['REFER%d_DBASE_LSB' % i] = base + mv
            want['REFER%d_NBR' % i] = 0 if not r else r.idx if r.long else r.num
            want['PINIT_RLIST_F%d' % i] = i
            want['INIT_RLIST_F%d' % i] = l0[i] if i < len(l0) else i
            want['INIT_RLIST_B%d' % i] = l1[i] if i < len(l1) else i

        flat = h264_lists(sps['nal'], 'seq',
                          [DEFAULT4[0]] * 3 + [DEFAULT4[1]] * 3 + DEFAULT8)
        lists = h264_lists(pps, 'pic', flat or
                           [DEFAULT4[0]] * 3 + [DEFAULT4[1]] * 3 + DEFAULT8)
        lists = lists or flat
        want['TYPE1_QUANT_E'] = lists is not None
        ck.compare(n, regs, want)

        pocs = b''.join(struct.pack('<ii', r.top, r.bottom)
                        if not r.missing else bytes(8) for r in refs)
        if tables[3680:3808] != pocs.ljust(128, b'\0'):
            ck.fail('picture %d: the order counts of the references' % n)
        if tables[3808:3816] != struct.pack('<ii', min(top, bottom), 0):
            ck.fail('picture %d: the order count' % n)
        raw = b''
        for l in lists or []:
            size = 4 if len(l) == 16 else 8
            raw += scale(bytes(l))
        if tables[3824:] != raw.ljust(272, b'\0'):
            ck.fail('picture %d: the scaling lists' % n)
        if hashlib.sha256(tables[:3680]).hexdigest() != CABAC:
            ck.fail('picture %d: the CABAC values' % n)
        dpb.finish(sps, h, top, bottom, cur)
        n += 1
    return n


# ---- H.265

def h265_rps(items, idx, known, in_slice):
    """a short-term set out of its elements: [(delta, used)] before, after"""
    vals = {}
    for _, name, _, val in items:
        vals.setdefault(name, val)
    if vals.get('inter_ref_pic_set_prediction_flag'):
        delta = vals.get('delta_idx_minus1', 0) + 1 if in_slice else 1
        rd = (1 - 2 * vals['delta_rps_sign']) * (vals['abs_delta_rps_minus1'] + 1)
        ref = known[idx - delta]
        entries = [d for d in ref[0] + ref[1]] + [(0, None)]
        out = []
        for j, (d, _) in enumerate(entries):
            used = vals['used_by_curr_pic_flag[%d]' % j]
            if used or vals.get('use_delta_flag[%d]' % j, 1):
                if d + rd:
                    out.append((d + rd, used))
        return (sorted((e for e in out if e[0] < 0), key=lambda e: -e[0]),
                sorted((e for e in out if e[0] > 0), key=lambda e: e[0]))
    out = ([], [])
    for side, sign in ((0, -1), (1, 1)):
        num = vals[('num_negative_pics', 'num_positive_pics')[side]]
        d = 0
        for i in range(num):
            d += sign * (vals['delta_poc_s%d_minus1[%d]' % (side, i)] + 1)
            out[side].append((d, vals['used_by_curr_pic_s%d_flag[%d]' % (side, i)]))
    return out


def h265_sps(n):
    sps = {'nal': n, 'rps': [], 'lsb_bits':
           n.get('log2_max_pic_order_cnt_lsb_minus4') + 4}
    num = n.get('num_short_term_ref_pic_sets')
    items = n.after('num_short_term_ref_pic_sets')
    stop = ('long_term_ref_pics_present_flag',)
    items = items[:[i for i, x in enumerate(items) if x[1] in stop][0]]
    sets, cur, count = [], [], None
    # a set starts with the prediction flag, the first one with its size
    for it in items:
        if it[1] == 'inter_ref_pic_set_prediction_flag' or \
           (it[1] == 'num_negative_pics' and not sets and not cur):
            if cur or sets:
                sets.append(cur)
            cur = []
        cur.append(it)
    if cur:
        sets.append(cur)
    sets = [s for s in sets if s]
    assert len(sets) == num, (len(sets), num)
    for i, s in enumerate(sets):
        sps['rps'].append(h265_rps(s, i, sps['rps'], False))
    sps['lt_poc'] = [v for _, x, _, v in n.items
                     if x.startswith('lt_ref_pic_poc_lsb_sps')]
    sps['lt_used'] = [v for _, x, _, v in n.items
                      if x.startswith('used_by_curr_pic_lt_sps_flag')]
    return sps


H265_INTRA8 = [16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18,
               17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
               24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31,
               29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115]
H265_INTER8 = [16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18,
               18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
               24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28,
               28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91]


def h265_scaling(sps, pps):
    """the bytes of the scaling list buffer"""
    src = pps if pps.get('pps_scaling_list_data_present_flag') else \
        sps if sps.get('sps_scaling_list_data_present_flag') else None
    lists = {}
    for size in range(4):
        for m in range(0, 6, 3 if size == 3 else 1):
            lists[size, m] = ([16] * 16 if not size else
                              H265_INTER8 if m >= 3 else H265_INTRA8, 16)
    default = dict(lists)
    if src:
        mark = ('pps_' if src is pps else 'sps_') + 'scaling_list_data_present_flag'
        it = iter([x for x in src.after(mark)
                   if x[1].startswith('scaling_list_') and
                   x[1] != 'scaling_list_enabled_flag'])
        for size in range(4):
            for m in range(0, 6, 3 if size == 3 else 1):
                name, val = next(it)[1::2]
                assert name.startswith('scaling_list_pred_mode_flag'), name
                if not val:
                    delta = next(it)[3] * (3 if size == 3 else 1)
                    lists[size, m] = (lists[size, m - delta] if delta else
                                      default[size, m])
                    continue
                last, dc = 8, 16
                if size > 1:
                    last = dc = next(it)[3] + 8
                vals = []
                for k in range(16 if not size else 64):
                    last = (last + next(it)[3] + 256) % 256
                    vals.append(last)
                lists[size, m] = (vals, dc)
    out = [lists[2, m][1] for m in range(6)] + [lists[3, m][1] for m in (0, 3)]
    out += [0] * 8
    for size in range(4):
        dim = 8 if size else 4
        for m in range(0, 6, 3 if size == 3 else 1):
            at = {yx: v for v, yx in zip(lists[size, m][0], diagonal(dim))}
            out += [at[y, x] for x in range(dim) for y in range(dim)]
    return bytes(out)


def check_h265(nals, runs, ck):
    spss, ppss, n = {}, {}, 0
    dpb, prev_tid0, leading = {}, 0, True
    pics = 0
    for nal in nals:
        if nal.title.startswith('Sequence Parameter'):
            spss[nal.get('sps_seq_parameter_set_id')] = h265_sps(nal)
        elif nal.title.startswith('Picture Parameter'):
            ppss[nal.get('pps_pic_parameter_set_id')] = nal
        if not nal.title.startswith('Slice') or \
           not nal.get('first_slice_segment_in_pic_flag'):
            continue
        pps = ppss[nal.get('slice_pic_parameter_set_id')]
        full = spss[pps.get('pps_seq_parameter_set_id')]
        sps, typ = full['nal'], nal.get('nal_unit_type')
        irap = 16 <= typ <= 23
        restart = irap and (typ != 21 or not pics)
        if irap:
            leading = restart
        if typ in (8, 9) and leading:
            continue
        size = 1 << full['lsb_bits']
        lsb = nal.get('slice_pic_order_cnt_lsb')
        msb = prev_tid0 - prev_tid0 % size
        if restart:
            msb = 0
        elif lsb < prev_tid0 % size and prev_tid0 % size - lsb >= size // 2:
            msb += size
        elif lsb > prev_tid0 % size and lsb - prev_tid0 % size > size // 2:
            msb -= size
        poc = msb + lsb
        if nal.get('nuh_temporal_id_plus1') == 1 and \
           not (typ <= 14 and typ % 2 == 0) and typ not in (7, 9):
            prev_tid0 = poc
        if restart:
            dpb = {}

        rps, longs = ([], []), []
        if typ not in (19, 20):
            num = len(full['rps'])
            if nal.get('short_term_ref_pic_set_sps_flag'):
                rps = full['rps'][nal.get('short_term_ref_pic_set_idx')]
            else:
                rps = h265_rps(nal.after('short_term_ref_pic_set_sps_flag'), num,
                               full['rps'], True)
            from_sps = nal.get('num_long_term_sps')
            cycle = 0
            for i in range(from_sps + nal.get('num_long_term_pics')):
                if i < from_sps:
                    k = nal.get('lt_idx_sps[%d]' % i)
                    val, used = full['lt_poc'][k], full['lt_used'][k]
                else:
                    val = nal.get('poc_lsb_lt[%d]' % i)
                    used = nal.get('used_by_curr_pic_lt_flag[%d]' % i)
                msb = nal.get('delta_poc_msb_present_flag[%d]' % i)
                if i in (0, from_sps):
                    cycle = 0
                cycle += nal.get('delta_poc_msb_cycle_lt[%d]' % i)
                if msb:
                    hit = [p for p in dpb if p == poc - poc % size + val -
                           cycle * size]
                else:
                    hit = [p for p in dpb if p % size == val]
                longs.append((hit[0], used))
        if n >= len(runs):
            n += 1
            continue
        regs, tables = runs[n]
        shorts = [poc + d for d, _ in rps[0] + rps[1]]
        dpb = {p: s for p, s in dpb.items()
               if p in shorts or p in [l for l, _ in longs]}
        before = [poc + d for d, u in rps[0] if u]
        behind = [poc + d for d, u in rps[1] if u]
        lt = [p for p, u in longs if u]
        entries = before + behind + lt
        lists = (entries, behind + before + lt)

        w = sps.get('pic_width_in_luma_samples')
        h = sps.get('pic_height_in_luma_samples')
        want = ck.common(regs, w, h, w - 2 * sps.get('conf_win_right_offset'))
        min_cb = sps.get('log2_min_luma_coding_block_size_minus3') + 3
        ctb = min_cb + sps.get('log2_diff_max_min_luma_coding_block_size')
        min_tb = sps.get('log2_min_luma_transform_block_size_minus2') + 2
        start = nal.end('slice_type')
        extra = nal.after('slice_type')
        stop = nal.pos('slice_temporal_mvp_enabled_flag')
        if typ in (19, 20):
            skip = sum(b for _, x, b, _ in extra if x == 'pic_output_flag')
        else:
            ends = [p + b for p, x, b, _ in extra if x.split('[')[0] in (
                'pic_output_flag', 'slice_pic_order_cnt_lsb',
                'short_term_ref_pic_set_sps_flag', 'short_term_ref_pic_set_idx',
                'delta_poc_msb_present_flag', 'num_long_term_pics',
                'delta_poc_msb_cycle_lt', 'used_by_curr_pic_s1_flag',
                'num_positive_pics', 'used_by_curr_pic_s0_flag',
                'used_by_curr_pic_flag', 'use_delta_flag')]
            skip = (stop if stop is not None else max(ends)) - start
        luma = up(w, 64) * up(h, 64)
        off = {'YBASE': 0, 'CBASE': luma, 'DBASE': luma * 3 // 2 + 128}
        off['TYBASE'] = off['DBASE'] + luma // 16
        off['TCBASE'] = off['TYBASE'] + luma // 64
        cur = ck.field(regs, 'DEC_OUT_YBASE_LSB')
        pcm = sps.get('pcm_enabled_flag')
        min_pcm = sps.get('log2_min_pcm_luma_coding_block_size_minus3') + 3
        want.update({
            'DEC_MODE': 12, 'WRITE_MVS_E': 1, 'IDR_PIC_E': irap,
            'HDR_SKIP_LENGTH': skip,
            'PIC_WIDTH_IN_CBS': w >> min_cb, 'PIC_HEIGHT_IN_CBS': h >> min_cb,
            'PARTIAL_CTB_X': w % (1 << ctb) != 0,
            'PARTIAL_CTB_Y': h % (1 << ctb) != 0,
            'MIN_CB_SIZE': min_cb, 'MAX_CB_SIZE': ctb, 'MIN_TRB_SIZE': min_tb,
            'MAX_TRB_SIZE': min_tb + sps.get(
                'log2_diff_max_min_luma_transform_block_size'),
            'MAX_INTER_HIERDEPTH': sps.get('max_transform_hierarchy_depth_inter'),
            'MAX_INTRA_HIERDEPTH': sps.get('max_transform_hierarchy_depth_intra'),
            'ASYM_PRED_E': sps.get('amp_enabled_flag'),
            'SAO_E': sps.get('sample_adaptive_offset_enabled_flag'),
            'STRONG_SMOOTH_E': sps.get('strong_intra_smoothing_enabled_flag'),
            'TEMPOR_MVP_E': sps.get('sps_temporal_mvp_enabled_flag') and
            typ not in (19, 20),
            'PCM_E': pcm,
            'SIGN_DATA_HIDE': pps.get('sign_data_hiding_enabled_flag'),
            'CU_QPD_E': pps.get('cu_qp_delta_enabled_flag'),
            'MAX_CU_QPD_DEPTH': pps.get('diff_cu_qp_delta_depth'),
            'INIT_QP': 26 + pps.get('init_qp_minus26'),
            'CH_QP_OFFSET': pps.get('pps_cb_qp_offset'),
            'CH_QP_OFFSET2': pps.get('pps_cr_qp_offset'),
            'SLICE_CHQP_FLAG': pps.get('pps_slice_chroma_qp_offsets_present_flag'),
            'WEIGHT_PRED_E': pps.get('weighted_pred_flag'),
            'WEIGHT_BIPR_IDC': pps.get('weighted_bipred_flag'),
            'TRANSQ_BYPASS_E': pps.get('transquant_bypass_enabled_flag'),
            'TRANSFORM_SKIP_E': pps.get('transform_skip_enabled_flag'),
            'CONST_INTRA_E': pps.get('constrained_intra_pred_flag'),
            'CABAC_INIT_PRESENT': pps.get('cabac_init_present_flag'),
            'REFPICLIST_MOD_E': pps.get('lists_modification_present_flag'),
            'PARALLEL_MERGE': pps.get('log2_parallel_merge_level_minus2') + 2,
            'DEPEND_SLICE_E': pps.get('dependent_slice_segments_enabled_flag'),
            'SLICE_HDR_EXT_E': pps.get(
                'slice_segment_header_extension_present_flag'),
            'SLICE_HDR_EBITS': pps.get('num_extra_slice_header_bits'),
            'REFIDX0_ACTIVE': pps.get('num_ref_idx_l0_default_active_minus1') + 1,
            'REFIDX1_ACTIVE': pps.get('num_ref_idx_l1_default_active_minus1') + 1,
            'FILT_SLICE_BORDER': pps.get(
                'pps_loop_filter_across_slices_enabled_flag'),
            'FILT_TILE_BORDER': pps.get(
                'loop_filter_across_tiles_enabled_flag'),
            'FILT_CTRL_PRES': pps.get('deblocking_filter_control_present_flag'),
            'FILT_OVERRIDE_E': pps.get('deblocking_filter_override_enabled_flag'),
            'FILTERING_DIS': pps.get('pps_deblocking_filter_disabled_flag'),
            'FILT_OFFSET_BETA': pps.get('pps_beta_offset_div2'),
            'FILT_OFFSET_TC': pps.get('pps_tc_offset_div2'),
            'TILE_ENABLE': pps.get('tiles_enabled_flag'),
            'NUM_TILE_COLS': pps.get('num_tile_columns_minus1') + 1,
            'NUM_TILE_ROWS': pps.get('num_tile_rows_minus1') + 1,
            'ENTR_CODE_SYNCH_E': pps.get('entropy_coding_sync_enabled_flag'),
            'REF_FRAMES': max(1, len(entries)),
            'REFER_LTERM_E': sum(1 << 15 - i for i, p in enumerate(entries)
                                 if p in lt),
            'DEC_OUT_Y_STRIDE': up(w * 4, 64), 'DEC_OUT_C_STRIDE': up(w * 4, 64),
            'TILE_BASE_LSB': ck.field(regs, 'TILE_BASE_LSB'),
            'SCALE_LIST_BASE_LSB': ck.field(regs, 'TILE_BASE_LSB') + 2048,
            'SCALING_LIST_E': sps.get('scaling_list_enabled_flag'),
        })
        if pcm:
            want.update({
                'PCM_BITDEPTH_Y': sps.get('pcm_sample_bit_depth_luma_minus1') + 1,
                'PCM_BITDEPTH_C': sps.get('pcm_sample_bit_depth_chroma_minus1') + 1,
                'MIN_PCM_SIZE': min_pcm, 'MAX_PCM_SIZE': min_pcm +
                sps.get('log2_diff_max_min_pcm_luma_coding_block_size'),
                'PCM_FILT_DISABLE': sps.get('pcm_loop_filter_disabled_flag')})
        cols = pps.get('num_tile_columns_minus1') + 1
        if cols > 1:
            lines = up(h, 64) * (cols - 1)
            edges = ck.field(regs, 'TILE_FILTER_BASE_LSB')
            want.update({'TILE_FILTER_BASE_LSB': edges,
                         'TILE_BSD_BASE_LSB': edges + lines * 8,
                         'TILE_SAO_BASE_LSB': edges + lines * 12})
        for part, add in off.items():
            want['DEC_OUT_%s_LSB' % part] = cur + add
        for i in range(16):
            here = i < len(entries)
            base = dpb[entries[i]] if here else cur
            for part, add in off.items():
                want['REFER%d_%s_LSB' % (i, part)] = base + add
            want['CUR_POC_%02d' % i] = poc - entries[i] if here else \
                0 if i == len(entries) else poc
            if entries:
                k = i % len(entries)
                want['INIT_RLIST_F%d' % i] = k
                want['INIT_RLIST_B%d' % i] = entries.index(lists[1][k])
        ck.compare(n, regs, want)

        cw, ch = (w + (1 << ctb) - 1) >> ctb, (h + (1 << ctb) - 1) >> ctb
        sizes = []
        for num, all_, name in ((cols, cw, 'column_width'),
                                (pps.get('num_tile_rows_minus1') + 1, ch,
                                 'row_height')):
            if num == 1 or pps.get('uniform_spacing_flag'):
                bounds = [all_ * i // num for i in range(num + 1)]
            else:
                bounds = [0]
                for i in range(num - 1):
                    bounds.append(bounds[-1] + 1 +
                                  pps.get('%s_minus1[%d]' % (name, i)))
                bounds.append(all_)
            sizes.append([b - a for a, b in zip(bounds, bounds[1:])])
        tiles = b''.join(struct.pack('<HH', x, y)
                         for y in sizes[1] for x in sizes[0])
        if tables[:len(tiles)] != tiles:
            ck.fail('picture %d: the tile sizes' % n)
        if sps.get('scaling_list_enabled_flag') and \
           tables[2048:2048 + 1008] != h265_scaling(sps, pps):
            ck.fail('picture %d: the scaling lists' % n)
        dpb[poc] = cur
        pics += 1
        n += 1
    return n


def check(fuzz, path):
    codec = 'h264' if '264' in os.path.basename(path) else 'h265'
    with tempfile.NamedTemporaryFile('r') as f:
        res = subprocess.run([fuzz, '-n', '0', '-d', f.name, path],
                             capture_output=True)
        lines = f.read().split('\n')
    runs = []
    for regs, tables in zip(lines[::2], lines[1::2]):
        runs.append(([int(x, 16) for x in regs.split()[1:]],
                     bytes.fromhex(tables.split()[1])))
    ck = Checker(codec)
    num = (check_h264 if codec == 'h264' else check_h265)(
        trace(path, codec), runs, ck)
    if res.returncode:
        ck.fail('the decoder gave: ' + res.stdout.decode().strip())
    if num != len(runs) or not runs:
        ck.fail('%d pictures, %d runs' % (num, len(runs)))
    print('%s: %d pictures, %s' % (os.path.basename(path), len(runs),
                                   '%d differences' % ck.bad if ck.bad else
                                   'all registers and tables as expected'))
    return ck.bad


if __name__ == '__main__':
    sys.exit(any([check(sys.argv[1], p) for p in sys.argv[2:]]))
