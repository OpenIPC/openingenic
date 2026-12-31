<!-- SPDX-License-Identifier: MIT -->
# Origin of the parts

Most of the code was written by studying the machine code of the closed libraries.

## Allegro DVT's source

The encoder of T31, T40 and T41 is Allegro DVT's, and the closed library contains its control software. The software is published as
`vcu-ctrl-sw` by Xilinx. We used the tag `xilinx_v2023.1`, which is under the plain MIT licence. Older tags have a licence that is
limited to Xilinx's devices; they were not used.

38 files are based on it. They keep the line

    SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>

They are most files of `avpu/front`, the bit writers in `avpu/core` (`bitstream.c`, `cabac.c`, `rbsp.c`, `avc_rbsp.c`, `hevc_rbsp.c`,
`avc_skip.c`, `hevc_skip.c`, `enc_bits.h`), and `bits.c`, `bits.h` and `cabac_tab.c` in `helix/core`. The text of the licence is that
of `LICENSE` in the root of the repository, with this line in place of its own.

## Published standards and proposals

- Video: ITU-T H.264 and H.265, for parameter sets, SEI, slice headers, NAL units and the contexts of CABAC.
- Rate control of T10, T20, T21, T23 and T30: the quadratic model of bits against QP of JVT-G012 and the one with a Lagrange
  multiplier of JCTVC-K0103.
- JPEG: ITU-T T.81, annex K, for the tables.
- Sound: ITU-T G.711 (tables 1 and 2) and G.726 (12/1990); IMA/DVI ADPCM.

`jpeg_quant.c`: the first table is the one of T.81, annex K.1, halved. The two others are data read out of the closed library.

## Interface of the SDK

`include/`, and headers such as `imp_audio.h`, `imp_dmic.h`, `imp_encoder_t23.h`, `imp_enc4x.h` and `osd_api.h`, declare what programs and
the libraries have in common. Names, order of the members and values are those of Ingenic's SDK, as programs built with it must go on
working. Small headers, for example `su_base.h`, `imp_log.h` and `imp_dmic.h`, are therefore the same as the SDK's but for order and
comments. The comments are ours. `include/imp_t31.h` was made by a script from the debug information of the headers of SDK 1.1.5 for T31,
with marks for what the SDK of T40 has otherwise. No file of the SDK, neither code nor header, was put into this directory. Programs
should be built with the headers of their SDK.

Log messages, names of threads and names of files under `/dev`, `/proc` and `/tmp` are those of the closed libraries, as scripts and
programs may look for them. Some messages therefore name internal functions of the closed library.

The closed libalog is a copy of liblog from Android (Apache License 2.0) with functions of Ingenic on top. Names, structures, texts and
behaviour of ours are the same, because programs need them. No source of Android was copied.
